#!/usr/bin/env python3
"""No SSH or package manager access: isolated files/SQLite/transport fixtures."""

import contextlib
import copy
import datetime
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import socket
import sqlite3
import subprocess
import sys
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, patch
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'ci'))
sys.path.insert(0, str(ROOT / 'scripts'))
import deploy_policy as policy
from deploy_transaction import apply_host, atomic_json, rollout
from deploy_backup_store import receive
from deploy_restore import health_probes
from deploy_storage import DeploymentStorage, StorageError, require_space
from deploy_release import (
    successful_execution,
    latest_full_run,
    trusted_release_ancestor,
    fresh_connectivity,
    main as controller_main,
    record_target,
    transport,
)
from deploy_host import (
    Host,
    backup_storage,
    check_debian_archive,
    command as host_command,
    package_identity_matches,
    preflight_debian_upgrade,
    validate_backup_inventory,
    validate_link_processes,
    verify_local_archive,
)
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.serialization import (
    Encoding,
    PrivateFormat,
    PublicFormat,
    NoEncryption,
)


def release():
    def packages(extension):
        return {
            n: {
                'filename': n + '-0.75-1.' + extension,
                'sha256': 'a' * 64,
                'size': 1,
                'version': '0.75-1',
            }
            for n in ('liner-notes', 'liner-notes-web', 'liner-notes-link')
        }

    return {
        'schema': 1,
        'source_sha': 'b' * 40,
        'version': '0.75',
        'tag': 'v0.75',
        'release_id': 123,
        'rollback_compatible': False,
        'platforms': {
            'freebsd15': {'liner-notes': packages('pkg')['liner-notes']},
            'rocky10': packages('rpm'),
            'debian13': packages('deb'),
        },
    }


class Fixture:
    """Durable subprocess fixture; the real OS package adapters have separate CI.

    Exercises state recovery and failure ordering without claiming production
    services or native package scripts ran inside this hosted unit test.
    """

    def __init__(self, path, target, failure=None):
        self.path, self.target, self.failure = path, target, failure
        path.mkdir()
        (path / 'version').write_text('old')
        (path / 'service').write_text('running')
        self.calls = []
        with contextlib.closing(sqlite3.connect(path / 'data.sqlite')) as db:
            db.execute('CREATE TABLE articles (body TEXT)')
            db.execute("INSERT INTO articles VALUES ('retained article')")
            db.commit()

    def operation(self, name, filename=None, content=None):
        self.calls.append(name)
        if self.failure == name:
            raise ValueError('injected failure containing SECRET')
        if filename:
            subprocess.run(
                [
                    sys.executable,
                    '-c',
                    'from pathlib import Path; import sys; Path(sys.argv[1]).write_text(sys.argv[2])',
                    str(self.path / filename),
                    content,
                ],
                check=True,
                capture_output=True,
            )

    def lock(self):
        return contextlib.nullcontext()

    def load_state(self, identity):
        path = self.path / 'state.json'
        return json.loads(path.read_text()) if path.exists() else None

    def save_state(self, identity, state):
        atomic_json(self.path / 'state.json', state)

    def finish_storage(self, identity, state):
        pass

    def preflight(self, doc):
        self.operation('preflight')
        return {'liner-notes': (self.path / 'version').read_text()}

    def stop(self):
        self.operation('stop', 'service', 'stopped')

    def start(self):
        self.operation('start', 'service', 'running')

    def backup(self, identity):
        self.operation('backup')
        # Actual independent SQLite copy + restore and digest, not a boolean
        # passed by the test as the backup result.
        with contextlib.closing(sqlite3.connect(self.path / 'data.sqlite')) as source:
            with contextlib.closing(sqlite3.connect(self.path / 'restored.sqlite')) as destination:
                source.backup(destination)
                assert destination.execute('SELECT body FROM articles').fetchall() == [
                    ('retained article',)
                ]
        data = (self.path / 'restored.sqlite').read_bytes()
        sink = self.path / 'offhost'
        sink.mkdir(mode=0o700)
        meta = {
            'id': self.target + '-' + identity,
            'sha256': hashlib.sha256(data).hexdigest(),
            'size': len(data),
        }
        receive(meta, io.BytesIO(data), sink)
        return dict(meta, restored=True, off_host_verified=True)

    def install(self, doc):
        self.operation('install', 'version', doc['version'])

    def health(self, doc):
        self.operation('health-after' if doc else 'health-before')
        assert (self.path / 'service').read_text() == 'running'
        with contextlib.closing(sqlite3.connect(self.path / 'data.sqlite')) as db:
            assert db.execute('SELECT body FROM articles').fetchall() == [('retained article',)]
        return {'liner-notes': (self.path / 'version').read_text()}


class Deployment(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.base = Path(self.temp.name)
        self.doc = release()
        self.auth = policy.authorization(self.doc, 100, 2, 34602508)

    def fixtures(self, failure=None):
        return {
            target: Fixture(self.base / str(i), target, failure if i == 1 else None)
            for i, target in enumerate(policy.TARGETS)
        }

    def test_telnet_health_probe_negotiates_fragmented_echo_and_fails_closed(self):
        probe = {
            'login': {
                'host': '127.0.0.1',
                'port': 2222,
                'transport': 'telnet',
                'exchanges': [
                    {'expect': 'banner'},
                    {'send': 'LOGIN fixture\r\n', 'expect': 'password'},
                    {'send': 'fixture-secret\r\n', 'expect': 'success'},
                ],
            }
        }
        stream = MagicMock()
        stream.__enter__.return_value = stream
        stream.recv.side_effect = [b'\xff', b'\xfb', b'\x01banner', b'password', b'success']
        with patch('deploy_restore.socket.create_connection', return_value=stream):
            health_probes(probe)
        self.assertEqual(
            [call.args[0] for call in stream.sendall.call_args_list],
            [b'\xff\xfd\x01', b'LOGIN fixture\r\n', b'fixture-secret\r\n'],
        )

        for chunks in ([b'banner'], [b'\xff\xfb\x01banner', b'\xff\xfc\x01password']):
            stream.reset_mock()
            stream.recv.side_effect = chunks
            with (
                patch('deploy_restore.socket.create_connection', return_value=stream),
                self.assertRaisesRegex(ValueError, 'has not accepted server echo'),
            ):
                health_probes(probe)
            self.assertNotIn(
                b'fixture-secret\r\n', [call.args[0] for call in stream.sendall.call_args_list]
            )

    def test_complete_three_node_sequence_and_repeated_apply(self):
        hosts = self.fixtures()
        order = []

        def apply(target, doc, auth):
            order.append(target)
            return apply_host(doc, auth, target, hosts[target])

        result = rollout(self.doc, self.auth, apply, dry_run=False)
        self.assertEqual(order, list(policy.TARGETS))
        self.assertTrue(all(r['result'] == 'healthy' for r in result))
        repeated = rollout(
            self.doc, policy.authorization(self.doc, 101, 1, 34602508), apply, dry_run=False
        )
        self.assertTrue(all(h.calls.count('install') == 1 for h in hosts.values()))
        self.assertTrue(
            all(
                r['approval']['run_id'] == 101 and r['original_approval']['run_id'] == 100
                for r in repeated
            )
        )

    def test_first_transport_failure_is_persisted_without_contacting_later_hosts(self):
        results, contacted = [], []
        output = self.base / 'audit.json'

        def invoke():
            raise RuntimeError('SECRET transport credential text')

        def apply(target, doc, approval):
            contacted.append(target)
            return record_target(
                target, doc, invoke, results, lambda: output.write_text(json.dumps(results))
            )

        with self.assertRaises(ValueError):
            rollout(self.doc, self.auth, apply, dry_run=False)
        self.assertEqual(contacted, [policy.TARGETS[0]])
        self.assertEqual(
            json.loads(output.read_text())[0]['result'], 'transport-or-admission-failed'
        )
        self.assertNotIn('SECRET', output.read_text())

    def test_failed_repeated_health_never_returns_old_success_audit(self):
        host = self.fixtures()[policy.TARGETS[0]]
        old = {
            'result': 'healthy',
            'source_sha': self.doc['source_sha'],
            'target': policy.TARGETS[0],
            'manifest_sha256': hashlib.sha256(policy.canonical(self.doc)).hexdigest(),
            'approval': {'run_id': 99},
            'finished_at': 'earlier',
        }
        host.save_state('', old)
        with patch.object(host, 'health', side_effect=ValueError('SECRET failure')):
            with self.assertRaises(ValueError):
                apply_host(self.doc, self.auth, policy.TARGETS[0], host)
        saved = host.load_state('')
        self.assertEqual(saved['result'], 'health-recheck-failed')
        self.assertEqual(saved['approval']['run_id'], 100)
        self.assertNotIn('SECRET', json.dumps(saved))
        self.assertNotIn('install', host.calls)
        self.assertNotIn('stop', host.calls)

    def test_admission_failure_still_emits_redacted_identity_audit(self):
        output = self.base / 'audit.json'
        with (
            patch.dict(
                os.environ,
                {
                    'GITHUB_REPOSITORY': 'untrusted/repo',
                    'GITHUB_SHA': self.doc['source_sha'],
                    'GITHUB_RUN_ID': '100',
                    'GITHUB_RUN_ATTEMPT': '2',
                },
            ),
            patch.object(
                sys, 'argv', ['deploy_release.py', '--release-id', '123', '--output', str(output)]
            ),
            self.assertRaises(ValueError),
        ):
            controller_main()
        result = json.loads(output.read_text())
        self.assertEqual(result['controller_sha'], self.doc['source_sha'])
        self.assertNotIn(
            'source_sha', result
        )  # unverified release identity is unknown at this point
        self.assertEqual(result['result'], 'rejected-or-stopped')
        self.assertEqual(result['run_attempt'], '2')

    def test_controller_distinguishes_plan_and_scoped_audit(self):
        from deploy_release import _audit_document, _plan_document

        targets = policy.SCOPES['freebsd']
        evidence = {'run': 42}
        approval = {'run_id': 100, 'run_attempt': 2, 'actor_id': 7}
        controller = 'c' * 40
        with patch.dict(os.environ, GITHUB_SHA=controller):
            plan = _plan_document(self.doc, targets, 'fixture phrase', evidence)
            audit = _audit_document(self.doc, targets, approval, evidence, [])
        for document in (plan, audit):
            self.assertEqual(document['controller_sha'], controller)
            self.assertEqual(document['source_sha'], self.doc['source_sha'])
            self.assertEqual(document['targets'], list(targets))
            self.assertEqual(document['ci_runs'], evidence)
        self.assertEqual(plan['production_connectivity'], 'not-checked-plan-only')
        self.assertNotIn('approval', plan)
        self.assertEqual(plan['approval_comment'], 'fixture phrase')
        self.assertNotIn('approval_comment', audit)
        self.assertEqual(audit['approval'], approval)
        self.assertEqual(audit['package_hashes'], {'freebsd15': {'liner-notes': 'a' * 64}})

    def test_default_plan_never_calls_transport(self):
        result = rollout(self.doc, self.auth, lambda *args: self.fail('SSH in dry run'))
        self.assertEqual(len(result), 3)

    def test_midway_failure_stops_later_hosts_and_requires_planned_restore(self):
        hosts = self.fixtures('health-after')

        def apply(target, doc, auth):
            return apply_host(doc, auth, target, hosts[target])

        with self.assertRaises(ValueError):
            rollout(self.doc, self.auth, apply, dry_run=False)
        self.assertEqual(hosts[policy.TARGETS[2]].calls, [])
        failed = hosts[policy.TARGETS[1]]
        self.assertEqual(failed.load_state('')['result'], 'planned-restore-required')
        self.assertNotIn('SECRET', (failed.path / 'state.json').read_text())
        self.assertEqual((failed.path / 'service').read_text(), 'stopped')
        with self.assertRaises(ValueError):
            apply_host(self.doc, self.auth, policy.TARGETS[1], failed)

    def test_repeated_rollout_after_midway_failure_rechecks_first_and_blocks_failed_host(self):
        hosts = self.fixtures('health-after')
        first, failed, later = (hosts[target] for target in policy.TARGETS)

        def apply(target, doc, auth):
            return apply_host(doc, auth, target, hosts[target])

        with self.assertRaises(ValueError):
            rollout(self.doc, self.auth, apply, dry_run=False)
        original = failed.load_state('')
        self.assertEqual(original['result'], 'planned-restore-required')
        self.assertEqual(original['approval']['run_id'], 100)
        calls = list(failed.calls)
        failed.failure = None
        # A fresh approval for the same release cannot clear the recovery hold.
        auth = policy.authorization(self.doc, 101, 1, 34602508)
        with self.assertRaisesRegex(ValueError, 'planned restore/recovery required'):
            rollout(self.doc, auth, apply, dry_run=False)
        self.assertEqual(first.calls.count('install'), 1)
        self.assertEqual(first.calls.count('health-after'), 2)
        self.assertEqual(failed.calls, calls)
        self.assertEqual(failed.load_state(''), original)
        self.assertEqual((failed.path / 'service').read_text(), 'stopped')
        self.assertEqual(later.calls, [])

    def test_backup_failure_prevents_install(self):
        host = Fixture(self.base / 'host', policy.TARGETS[0], 'backup')
        with self.assertRaises(ValueError):
            apply_host(self.doc, self.auth, policy.TARGETS[0], host)
        self.assertNotIn('install', host.calls)

    def test_debian_depends_must_already_be_installed_before_service_stop(self):
        packages = {'liner-notes': {'filename': 'candidate.deb', 'version': '0.75-1'}}
        good = (
            'Inst liner-notes [0.74-1] (0.75-1 local-deb [amd64])\n'
            'Conf liner-notes (0.75-1 local-deb [amd64])'
        )
        with patch('deploy_host.command', return_value=good) as simulate:
            preflight_debian_upgrade(self.base, packages)
            self.assertEqual(
                simulate.call_args.args[0],
                [
                    '/usr/bin/apt-get',
                    '--simulate',
                    '--no-install-recommends',
                    '--no-remove',
                    'install',
                    str(self.base / 'candidate.deb'),
                ],
            )
        for invalid in (
            'Inst libssh-4:amd64 (0.11.5 Debian [amd64])\n' + good,
            good + '\nConf unrelated (1.0 Debian [amd64])',
            good + '\nRemv unrelated [1.0]',
            good.replace('0.75-1', '0.75-2'),
            '0 upgraded, 0 newly installed, 0 to remove',
        ):
            with (
                self.subTest(plan=invalid),
                patch('deploy_host.command', return_value=invalid),
                self.assertRaises(ValueError),
            ):
                preflight_debian_upgrade(self.base, packages)

    def test_local_backup_is_explicit_and_unverified_archive_blocks_install(self):
        self.assertEqual(backup_storage({'backup_sink': {}}), 'off-host')
        self.assertEqual(backup_storage({'backup_storage': 'local'}), 'local')
        for profile in (
            {},
            {'backup_storage': 'local', 'backup_sink': {}},
            {'backup_storage': 'nfs', 'backup_sink': {}},
        ):
            with self.assertRaises(ValueError):
                backup_storage(profile)

        target = policy.TARGETS[0]
        for index, (restored, verified) in enumerate(((True, True), (False, True), (True, False))):
            host = Fixture(self.base / str(index), target)
            receipt = {
                'id': 'backup-test',
                'sha256': '1' * 64,
                'storage': 'local',
                'restored': restored,
                'local_verified': verified,
            }
            with patch.object(host, 'backup', return_value=receipt):
                if restored and verified:
                    state = apply_host(self.doc, self.auth, target, host)
                    self.assertEqual(state['backup_storage'], 'local')
                    self.assertEqual(state['result'], 'healthy')
                else:
                    with self.assertRaises(ValueError):
                        apply_host(self.doc, self.auth, target, host)
                    self.assertNotIn('install', host.calls)

    @unittest.skipUnless(os.name == 'posix', 'Local archive permissions require POSIX')
    def test_local_backup_retains_private_archive_and_rejects_corruption(self):
        host = object.__new__(Host)
        host.root = self.base / 'state'
        host.root.mkdir(mode=0o700)
        host.target = policy.TARGETS[2]
        host.backup_storage = 'local'
        data = self.base / 'data.sqlite'
        with contextlib.closing(sqlite3.connect(data)) as db:
            db.execute('CREATE TABLE articles (body TEXT)')
            db.execute("INSERT INTO articles VALUES ('retained article')")
            db.commit()
        host.profile = {
            'target': host.target,
            'backup_roots': {'data': [str(data)]},
            'database_checks': [{'path': str(data), 'query': 'SELECT body FROM articles'}],
            'restore_application': {'data_root': str(data.parent)},
        }
        host.storage = DeploymentStorage(host.root, host.profile)
        host.package_bytes = 0
        identity = policy.transaction_id(self.doc)
        previous_umask = os.umask(0o077)
        self.addCleanup(os.umask, previous_umask)
        with (
            patch('deploy_host.trusted', side_effect=Path),
            patch('deploy_restore.verify_application') as restore,
            patch(
                'deploy_host.machine_identity',
                side_effect=AssertionError('network backup selected'),
            ),
        ):
            result = host.backup(identity)
            restore.assert_called_once()
            self.assertEqual(result['archive'], identity + '.tar.gz')
            archive = host.root / result['archive']
            original = archive.read_bytes()
            self.assertTrue(original.startswith(bytes.fromhex('1f8b')))
            self.assertTrue(result['local_verified'])
            self.assertEqual(archive.stat().st_mode & 0o777, 0o600)
            with self.assertRaises(ValueError):
                host.backup(identity)
            self.assertEqual(archive.read_bytes(), original)
            archive.write_bytes(b'corrupted')
            with self.assertRaises(ValueError):
                verify_local_archive(archive, result['sha256'])

    def test_partly_stopped_service_is_never_reported_as_preflight_failure(self):
        host = Fixture(self.base / 'host', policy.TARGETS[0], 'stop')
        with self.assertRaises(ValueError):
            apply_host(self.doc, self.auth, policy.TARGETS[0], host)
        self.assertEqual(host.load_state('')['result'], 'planned-restore-required')
        self.assertNotIn('install', host.calls)

    def test_preflight_failure_does_not_stop_service(self):
        host = Fixture(self.base / 'host', policy.TARGETS[0], 'preflight')
        with self.assertRaises(ValueError):
            apply_host(self.doc, self.auth, policy.TARGETS[0], host)
        self.assertNotIn('stop', host.calls)

    def test_interrupted_state_cannot_be_reapplied(self):
        host = Fixture(self.base / 'host', policy.TARGETS[0])
        host.save_state(
            '',
            {
                'manifest_sha256': hashlib.sha256(policy.canonical(self.doc)).hexdigest(),
                'result': 'installed',
            },
        )
        with self.assertRaises(ValueError):
            apply_host(self.doc, self.auth, policy.TARGETS[0], host)
        self.assertEqual(host.calls, [])

    @unittest.skipUnless(os.name == 'posix', 'POSIX host flock is exercised on hosted Linux')
    def test_failed_host_transaction_blocks_a_different_release(self):
        host = object.__new__(Host)
        host.root = self.base
        atomic_json(self.base / 'previous-release.json', {'result': 'planned-restore-required'})
        with self.assertRaises(ValueError):
            with host.lock():
                self.fail('A different release bypassed unresolved recovery')

    def test_approval_binding_rejects_tampering_expiry_and_new_sha(self):
        for field, value in [
            ('source_sha', 'c' * 40),
            ('release_id', 124),
            ('targets', list(reversed(policy.TARGETS))),
            ('manifest_sha256', 'd' * 64),
        ]:
            changed = dict(self.auth, **{field: value})
            with self.subTest(field=field), self.assertRaises(ValueError):
                policy.validate_authorization(changed, self.doc, policy.TARGETS[0])
        with self.assertRaises(ValueError):
            policy.validate_authorization(
                self.auth, self.doc, policy.TARGETS[0], now=self.auth['expires_at']
            )
        with self.assertRaises(ValueError):
            policy.validate_authorization(
                self.auth, dict(self.doc, source_sha='f' * 40), policy.TARGETS[0]
            )

    def test_signatures_reject_changed_artifact_or_another_key(self):
        key = Ed25519PrivateKey.generate()
        private = key.private_bytes(Encoding.PEM, PrivateFormat.PKCS8, NoEncryption())
        public = key.public_key().public_bytes(Encoding.PEM, PublicFormat.SubjectPublicKeyInfo)
        envelope = policy.sign(self.doc, private)
        self.assertEqual(policy.verify(envelope, public), self.doc)
        envelope['document']['platforms']['rocky10']['liner-notes']['sha256'] = 'e' * 64
        with self.assertRaises(ValueError):
            policy.verify(envelope, public)

    def test_environment_review_requires_exact_current_attempt(self):
        env = {
            'id': 7,
            'name': 'production-release',
            'protection_rules': [
                {
                    'type': 'required_reviewers',
                    'reviewers': [{'type': 'User', 'reviewer': {'id': 34602508}}],
                }
            ],
            'deployment_branch_policy': {'custom_branch_policies': True},
        }
        branches = {'branch_policies': [{'name': 'main', 'type': 'branch'}]}
        approval = {
            'state': 'approved',
            'environments': [{'id': 7}],
            'user': {'id': 34602508},
            'comment': policy.approval_phrase(self.doc, 100, 2),
        }
        self.assertEqual(
            policy.validate_environment(env, branches, [approval], self.doc, 100, 2), 34602508
        )
        for reviews, attempt in [
            ([], 2),
            ([approval], 3),
            ([dict(approval, comment='approved')], 2),
            ([dict(approval, user={'id': 1})], 2),
        ]:
            with self.assertRaises(ValueError):
                policy.validate_environment(env, branches, reviews, self.doc, 100, attempt)
        with self.assertRaises(ValueError):
            policy.validate_environment(
                env, {'branch_policies': [{'name': '*'}]}, [approval], self.doc, 100, 2
            )

    def test_pem_reformatting_is_not_a_separate_approval_key(self):
        key = (
            Ed25519PrivateKey.generate()
            .public_key()
            .public_bytes(Encoding.PEM, PublicFormat.SubjectPublicKeyInfo)
        )
        self.assertEqual(
            policy.public_key_identity(key), policy.public_key_identity(key.replace(b'\n', b'\r\n'))
        )
        other = (
            Ed25519PrivateKey.generate()
            .public_key()
            .public_bytes(Encoding.PEM, PublicFormat.SubjectPublicKeyInfo)
        )
        self.assertNotEqual(policy.public_key_identity(key), policy.public_key_identity(other))

    def test_skipped_successful_workflow_does_not_count_as_test(self):
        jobs = {
            'total_count': 1,
            'jobs': [
                {
                    'conclusion': 'success',
                    'steps': [{'name': 'actual test', 'conclusion': 'skipped'}],
                }
            ],
        }
        with self.assertRaises(ValueError):
            successful_execution(jobs, 'actual test')
        jobs['jobs'][0]['steps'][0]['conclusion'] = 'success'
        successful_execution(jobs, 'actual test')
        with self.assertRaises(ValueError):
            successful_execution(jobs, 'actual test', 2)

    def test_solaris_daily_evidence_keeps_exact_sha_and_latest_result(self):
        from deploy_release import GATES

        event = GATES['solaris'][1]
        self.assertEqual(event, 'schedule')
        base = {
            'id': 1,
            'run_number': 1,
            'run_attempt': 1,
            'head_branch': 'main',
            'head_sha': self.doc['source_sha'],
            'status': 'completed',
            'conclusion': 'success',
            'event': 'push',
        }
        for kind in ('push', 'schedule', 'workflow_dispatch'):
            run = dict(base, event=kind)
            self.assertEqual(
                latest_full_run({'workflow_runs': [run]}, self.doc['source_sha'], event, 'solaris'),
                1,
            )
        scheduled = dict(base, id=2, run_number=2, event='schedule')
        for state in ({'conclusion': 'failure'}, {'status': 'in_progress', 'conclusion': None}):
            with self.subTest(state=state), self.assertRaises(ValueError):
                latest_full_run(
                    {'workflow_runs': [base, dict(scheduled, **state)]},
                    self.doc['source_sha'],
                    event,
                    'solaris',
                )
        for state in (
            {'head_sha': 'f' * 40},
            {'head_branch': 'feature'},
            {'event': 'pull_request'},
        ):
            with self.subTest(state=state), self.assertRaises(ValueError):
                latest_full_run(
                    {'workflow_runs': [dict(scheduled, **state)]},
                    self.doc['source_sha'],
                    event,
                    'solaris',
                )

    def test_manual_full_run_allowed_but_new_failed_attempt_cannot_be_hidden(self):
        base = {
            'id': 1,
            'run_number': 1,
            'run_attempt': 1,
            'head_branch': 'main',
            'head_sha': self.doc['source_sha'],
            'status': 'completed',
            'conclusion': 'success',
            'event': 'push',
        }
        manual = dict(base, id=2, run_number=2, event='workflow_dispatch')
        self.assertEqual(
            latest_full_run(
                {'workflow_runs': [base, manual]}, self.doc['source_sha'], 'push', 'test'
            ),
            2,
        )
        failed = dict(manual, run_attempt=2, conclusion='failure')
        with self.assertRaises(ValueError):
            latest_full_run(
                {'workflow_runs': [base, failed]}, self.doc['source_sha'], 'push', 'test'
            )
        with self.assertRaises(ValueError):
            latest_full_run(
                {'workflow_runs': [dict(manual, head_branch='feature')]},
                self.doc['source_sha'],
                'push',
                'test',
            )

    def test_later_main_controller_requires_release_ancestry(self):
        release_sha, controller_sha = 'a' * 40, 'b' * 40
        comparison = {
            'status': 'ahead',
            'base_commit': {'sha': release_sha},
            'merge_base_commit': {'sha': release_sha},
        }
        with patch(
            'deploy_release.api', side_effect=[{'object': {'sha': controller_sha}}, comparison]
        ):
            trusted_release_ancestor(release_sha, controller_sha)
        for changed in (
            dict(comparison, status='diverged'),
            dict(comparison, merge_base_commit={'sha': 'c' * 40}),
        ):
            with patch(
                'deploy_release.api', side_effect=[{'object': {'sha': controller_sha}}, changed]
            ):
                with self.assertRaises(ValueError):
                    trusted_release_ancestor(release_sha, controller_sha)
        with patch('deploy_release.api', return_value={'object': {'sha': 'c' * 40}}):
            with self.assertRaises(ValueError):
                trusted_release_ancestor(release_sha, controller_sha)

    def test_production_preflight_requires_recent_executed_step(self):
        now = datetime.datetime(2026, 11, 9, tzinfo=datetime.timezone.utc)
        for seconds, accepted in [(0, True), (3600, True), (3601, False), (-1, False)]:
            jobs = {
                'jobs': [
                    {
                        'conclusion': 'success',
                        'steps': [
                            {
                                'name': 'Verify production SSH access',
                                'conclusion': 'success',
                                'completed_at': (
                                    now - datetime.timedelta(seconds=seconds)
                                ).isoformat(),
                            }
                        ],
                    }
                ]
            }
            if accepted:
                fresh_connectivity(jobs, now)
            else:
                with self.assertRaises(ValueError):
                    fresh_connectivity(jobs, now)
        with self.assertRaises(ValueError):
            fresh_connectivity({'jobs': []}, now)

    def test_package_and_service_commands_are_closed(self):
        for platform, packages in self.doc['platforms'].items():
            command = policy.package_commands(platform, packages, self.base)[0]
            self.assertNotIn('delete', command)
            self.assertNotIn('remove', command)
            if platform == 'freebsd15':
                self.assertEqual(command[-1], 'liner-notes')
                self.assertIn('liner_notes_release', command)
            for forbidden in ('apache24', 'SofChat', 'reboot', 'httpd.service'):
                with self.assertRaises(ValueError):
                    policy.service_command(platform, forbidden, 'stop')
            with self.assertRaises(ValueError):
                policy.package_commands(
                    platform, {'apache24': {'filename': 'apache.pkg'}}, self.base
                )

    def test_backup_inventory_requires_explicit_feature_coverage(self):
        profile = json.loads((ROOT / 'ci/deploy-host.example.json').read_text())
        validate_backup_inventory(profile, 'freebsd15')

        for feature in ('binaries', 'web', 'link', 'vault'):
            broken = copy.deepcopy(profile)
            broken['backup_roots'][feature] = []
            with self.assertRaises(ValueError):
                validate_backup_inventory(broken, 'freebsd15')
        broken = copy.deepcopy(profile)
        broken['backup_features']['web'] = False
        broken['backup_roots']['web'] = []
        with self.assertRaises(ValueError):
            validate_backup_inventory(broken, 'freebsd15')
        profile['services'] = ['liner_notes']
        profile['backup_features']['web'] = False
        profile['backup_roots']['web'] = []
        validate_backup_inventory(profile, 'freebsd15')

    def test_unmanaged_link_is_rejected_before_service_stop(self):
        process = '64964 /usr/local/bin/python3.12 -B /usr/local/share/liner-notes/scripts/link_service.py serve --config /etc/fixture.toml'
        validate_link_processes(process, True, {64964})
        for managed, owners, text in [
            (False, {64964}, process),
            (True, {64963}, process),
            (True, {0}, process.replace('64964 ', '0 ', 1)),
        ]:
            with self.assertRaises(ValueError):
                validate_link_processes(text, managed, owners)
        validate_link_processes('80 /usr/local/sbin/httpd -D FOREGROUND', False, set())

    def test_link_can_use_dedicated_liner_link_account(self):
        directory = MagicMock(spec=Path)
        directory.is_dir.return_value = True
        directory.stat.return_value = SimpleNamespace(st_mode=0o700)
        for target in policy.TARGETS:
            platform = policy.PLATFORMS[target]
            services = policy.SERVICES[platform]
            profile = {
                'target': target,
                'state_directory': '/private-state',
                'services': [services[0], services[2]],
                'quiescence_users': ['liner_notes', 'liner_link'],
                'backup_roots': {'doors': []},
                'probes': {k: {} for k in ('login', 'article', 'mail', 'link')},
                'backup_storage': 'local',
            }
            with (
                self.subTest(target=target),
                patch('deploy_host.trusted', return_value=directory),
                patch('deploy_host.validate_backup_inventory'),
                patch('deploy_host.COMMAND_LOG', None),
            ):
                Host(profile)
                profile['quiescence_users'] = ['liner_notes']
                with self.assertRaisesRegex(ValueError, 'Known service owner missing'):
                    Host(profile)

    def test_freebsd_process_inventory_parses_separate_uid_and_command_fields(self):
        host = object.__new__(Host)
        host.platform = 'freebsd15'
        host.profile = {'services': ['liner_notes'], 'quiescence_users': ['liner_notes']}
        process = '1007 /usr/local/bin/python3.12 /usr/local/share/liner-notes/scripts/link_service.py serve'
        users = SimpleNamespace(getpwnam=lambda name: SimpleNamespace(pw_uid=995))
        with (
            patch.dict(sys.modules, {'pwd': users}),
            patch('deploy_host.command', return_value=process) as ps,
        ):
            with self.assertRaisesRegex(ValueError, 'no managed stop/backup owner'):
                host.check_service_inventory()
        ps.assert_called_once_with(['/bin/ps', '-ax', '-o', 'uid=', '-o', 'command='])

    @unittest.skipUnless(os.name == 'posix', 'POSIX service accounts are exercised on hosted Linux')
    def test_omitted_running_service_is_rejected_without_stop(self):
        host = object.__new__(Host)
        host.platform = 'rocky10'
        host.profile = {'services': ['liner-notes.service'], 'quiescence_users': ['liner_notes']}
        commands = []

        def status(argv, **kwargs):
            commands.append(argv)
            self.assertNotIn('stop', argv)
            if argv[0].endswith('/ps'):
                return ''
            if 'show' in argv:
                return 'liner_notes'
            if 'is-active' in argv:
                return 0, 'active'
            self.fail('Unexpected service operation')

        with (
            patch('pwd.getpwnam', return_value=SimpleNamespace(pw_uid=1001)),
            patch('deploy_host.command', side_effect=status),
        ):
            with self.assertRaisesRegex(ValueError, 'Omitted BBS service'):
                host.check_service_inventory()
        self.assertEqual(commands[-1][-1], 'liner-notes-web.service')

    def test_installed_inventory_preserves_multiple_kernel_versions(self):
        host = object.__new__(Host)
        host.platform = 'rocky10'
        output = (
            'kernel-core\t6.12.1\tx86_64\nkernel-core\t6.12.2\tx86_64\nliner-notes\t0.75-1\tx86_64'
        )
        with patch('deploy_host.command', return_value=output):
            inventory = host.inventory()
        self.assertEqual(len(inventory), 3)
        self.assertEqual(inventory['liner-notes'], ['0.75-1', 'x86_64'])

    def test_debian_inventory_separates_residual_configs_and_installed_policy(self):
        host = object.__new__(Host)
        host.platform = 'debian13'
        output = 'liner-notes\t0.76.4-1\tinstalled\nliner-notes-web\t0.76.4-1\tconfig-files\nliner-notes-apparmor\t0.76.4-1\tinstalled'
        with patch('deploy_host.command', return_value=output):
            inventory = host.inventory()
        self.assertIn('liner-notes-apparmor', inventory)
        self.assertNotIn('liner-notes-web', inventory)
        self.assertEqual(len(inventory), 3)
        with (
            patch('deploy_host.command', return_value='liner-notes\t0.76.4-1\tunpacked'),
            self.assertRaises(ValueError),
        ):
            host.inventory()

    def test_debian_archive_platform(self):
        for name, arch in [
            ('liner-notes', 'amd64'),
            ('liner-notes-web', 'all'),
            ('liner-notes-link', 'all'),
        ]:
            metadata = f'Package: {name}\nVersion: 0.77-1\nArchitecture: '
            check_debian_archive(name, '0.77-1', metadata + arch)
            with self.assertRaises(ValueError):
                check_debian_archive(name, '0.77-1', metadata + 'i386')

    def test_rocky_identity_uses_signed_rpm_filename(self):
        package = dict(filename='liner-notes-0.75-1.el10.x86_64.rpm', version='0.75-1')
        self.assertTrue(
            package_identity_matches('rocky10', 'liner-notes', ['0.75-1.el10', 'x86_64'], package)
        )
        for identity in (
            ['0.75-1', 'x86_64'],
            ['0.75-1.el9', 'x86_64'],
            ['0.75-1.el10', 'aarch64'],
            ['0.75-2.el10', 'x86_64'],
        ):
            with self.subTest(identity=identity):
                self.assertFalse(
                    package_identity_matches('rocky10', 'liner-notes', identity, package)
                )
        policy_package = dict(
            filename='liner-notes-selinux-0.1.0-1.el10.noarch.rpm', version='0.1.0-1.el10'
        )
        self.assertTrue(
            package_identity_matches(
                'rocky10', 'liner-notes-selinux', ['0.1.0-1.el10', 'noarch'], policy_package
            )
        )

    def test_package_policy_requires_complete_set_and_provenance_version(self):
        policy.validate_release(self.doc)
        changed = copy.deepcopy(self.doc)
        del changed['platforms']['debian13']['liner-notes-web']
        with self.assertRaises(ValueError):
            policy.validate_release(changed)

        optional = copy.deepcopy(self.doc)
        optional['platforms']['rocky10']['liner-notes-selinux'] = dict(
            optional['platforms']['rocky10']['liner-notes'],
            filename='liner-notes-selinux-0.1.0-1.el10.noarch.rpm',
            version='0.1.0-1.el10',
        )
        policy.validate_release(optional)
        changed = copy.deepcopy(self.doc)
        changed['platforms']['freebsd15']['liner-notes']['version'] = '0.74.1'
        with self.assertRaises(ValueError):
            policy.validate_release(changed)

    def test_missing_installed_component_is_rejected_before_package_access(self):
        host = object.__new__(Host)
        host.platform = 'rocky10'
        host.root = self.base / 'component-state'
        host.root.mkdir()
        host.profile = {'incoming_directory': str(self.base / 'incoming')}
        host.inventory = lambda: {
            'liner-notes': ['0.74.1', 'x86_64'],
            'liner-notes-selinux': ['0.1.0-1.el10', 'noarch'],
        }
        with patch('deploy_host.command', side_effect=AssertionError('Unexpected OS operation')):
            with self.assertRaisesRegex(ValueError, 'omits an installed BBS component'):
                host.preflight(self.doc)

    @unittest.skipUnless(
        os.name == 'posix', 'POSIX O_NOFOLLOW package-copy guard is exercised on hosted Linux'
    )
    def test_real_adapter_rejects_package_hash_before_any_package_command(self):
        host = object.__new__(Host)
        host.root = self.base / 'state'
        host.root.mkdir()
        host.platform = 'rocky10'
        incoming = self.base / 'incoming'
        folder = incoming / policy.transaction_id(self.doc)
        folder.mkdir(parents=True)
        (folder / self.doc['platforms']['rocky10']['liner-notes']['filename']).write_bytes(b'x')
        host.profile = {'incoming_directory': str(incoming)}
        host.storage = MagicMock()
        host.backup_roots = lambda: []
        host.inventory = lambda: {'liner-notes': ['0.74.1-1', 'x86_64']}
        with patch(
            'deploy_host.command',
            side_effect=AssertionError('package command ran before hash verification'),
        ):
            with self.assertRaisesRegex(ValueError, 'integrity mismatch'):
                host.preflight(self.doc)

    def test_storage_error_is_reported_and_services_are_not_stopped(self):
        target = policy.TARGETS[0]
        host = Fixture(self.base / 'storage-error', target)
        with patch.object(host, 'preflight', side_effect=StorageError('private capacity detail')):
            with self.assertRaises(StorageError):
                apply_host(self.doc, self.auth, target, host)
        state = host.load_state('')
        self.assertEqual(
            (state['result'], state['reason']), ('preflight-failed', 'storage-budget-exceeded')
        )
        self.assertNotIn('private capacity detail', json.dumps(state))

    def test_disk_budget_adds_simultaneous_writes_on_shared_filesystem(self):
        with patch('deploy_storage.shutil.disk_usage', return_value=SimpleNamespace(free=200)):
            require_space([(self.base, 80), (self.base, 90)], 30)
            with self.assertRaises(StorageError):
                require_space([(self.base, 80), (self.base, 90)], 31)

    @unittest.skipUnless(os.name == 'posix', 'Private modes and POSIX work-directory cleanup')
    def test_generations_preserve_fallback_and_failed_artifacts(self):
        target = policy.TARGETS[0]
        storage = DeploymentStorage(
            self.base,
            {'target': target, 'backup_retention': {'keep_generations': 2, 'max_bytes': 24}},
        )
        records = {}
        for number in range(1, 5):
            identity = f'{number}-' + 'a' * 40
            filename = identity + ('.tar.gz' if number == 3 else '.tar')
            (self.base / filename).write_bytes(b'x' * 6)
            (self.base / filename).chmod(0o600)
            work = self.base / (identity + '-restore')
            work.mkdir(mode=0o700)
            (work / 'copied-data').write_bytes(b'scratch')
            records[identity] = {
                'target': target,
                'source_sha': 'a' * 40,
                'backup_storage': 'local',
                'result': 'healthy' if number <= 3 else 'planned-restore-required',
                'backup_id': target + '-' + identity,
                'backup_sha256': 'b' * 64,
                'backup_archive': filename,
                'finished_at': f'2026-01-0{number}T00:00:00+00:00',
            }
        storage.reconcile(records)
        self.assertEqual(
            [p.name for p in self.base.glob('*-restore')], ['4-' + 'a' * 40 + '-restore']
        )
        with self.assertRaises(StorageError):
            storage.prune(records, incoming=15)
        self.assertEqual(len(list(self.base.glob('*.tar*'))), 4)
        storage.prune(records, incoming=8)
        self.assertEqual(sorted(p.name[0] for p in self.base.glob('*.tar*')), ['3', '4'])

    @unittest.skipUnless(os.name == 'posix', 'Private evidence permissions')
    def test_success_log_rotation_keeps_verified_compressed_evidence(self):
        storage = DeploymentStorage(self.base, {'target': policy.TARGETS[0]})
        log = self.base / 'commands.log'
        evidence = b'retained command result\n' * 200
        for _ in range(2):
            log.write_bytes(evidence)
            log.chmod(0o600)
            storage.compress_evidence()
            self.assertFalse(log.exists())
            (archived,) = (self.base / 'archived').glob('commands-*.jsonl.gz')
            self.assertEqual(archived.stat().st_mode & 0o777, 0o600)
            self.assertEqual(gzip.decompress(archived.read_bytes()), evidence)

    def test_controller_keeps_uploads_on_uncertain_or_inconsistent_result(self):
        target = policy.TARGETS[0]
        report = {'target': target, 'source_sha': self.doc['source_sha'], 'result': 'healthy'}
        for change, code in (({'result': 'pending'}, 0), ({'source_sha': 'stale'}, 0), ({}, 1)):
            response = json.dumps({**report, **change}).encode()
            with (
                self.subTest(change=change, code=code),
                patch('deploy_release.subprocess.run') as remote,
            ):
                remote.return_value = SimpleNamespace(returncode=code, stdout=response)
                args = (target, {'document': self.doc}, {}, self.base, self.base / 'key')
                if change.get('result') == 'pending':
                    self.assertEqual(transport(*args)['result'], 'pending')
                else:
                    with self.assertRaises(ValueError):
                        transport(*args)
                self.assertIn('input', remote.call_args.kwargs)

    def test_controller_marks_unclean_upload_after_final_report(self):
        target = policy.TARGETS[0]
        report = {'target': target, 'source_sha': self.doc['source_sha'], 'result': 'healthy'}

        def remote(argv, **kwargs):
            if kwargs.get('timeout') == 30:
                raise subprocess.TimeoutExpired('mock cleanup', 30)
            return SimpleNamespace(returncode=0, stdout=json.dumps(report).encode())

        with patch('deploy_release.subprocess.run', side_effect=remote):
            result = transport(target, {'document': self.doc}, {}, self.base, self.base / 'key')
        self.assertEqual(result, {**report, 'incoming_cleanup': 'cleanup-pending'})

    def test_controller_cleans_only_manifest_listed_uploads_after_terminal_report(self):
        target = policy.TARGETS[0]
        terminal = {
            'target': target,
            'source_sha': self.doc['source_sha'],
            'result': 'planned-restore-required',
        }
        calls = []

        def remote(argv, **kwargs):
            calls.append(argv)
            return SimpleNamespace(returncode=0, stdout=json.dumps(terminal).encode())

        with patch('deploy_release.subprocess.run', side_effect=remote):
            self.assertEqual(
                transport(target, {'document': self.doc}, {}, self.base, self.base / 'key'),
                terminal,
            )
        self.assertIn('df -Pk', calls[0][-1])
        self.assertIn('rm -f', calls[-1][-1])
        self.assertIn('rmdir', calls[-1][-1])
        self.assertNotIn('rm -rf', calls[-1][-1])
        calls.clear()
        with patch('deploy_release.subprocess.run', side_effect=remote):
            terminal.clear()
            with self.assertRaises(ValueError):
                transport(target, {'document': self.doc}, {}, self.base, self.base / 'key')
        self.assertNotIn('rm -f', calls[-1][-1])

    def test_offhost_sink_rejects_corruption_and_accepts_exact_retry(self):
        root = self.base / 'sink'
        root.mkdir(mode=0o700)
        payload = b'isolated backup data'
        meta = {
            'id': policy.TARGETS[0] + '-' + policy.transaction_id(self.doc),
            'sha256': hashlib.sha256(payload).hexdigest(),
            'size': len(payload),
        }
        receive(meta, io.BytesIO(payload), root)
        receive(meta, io.BytesIO(payload), root)
        with self.assertRaises(ValueError):
            receive(meta, io.BytesIO(b'x' * len(payload)), root)
        self.assertEqual((root / (meta['id'] + '.tar')).read_bytes(), payload)

    @unittest.skipUnless(os.name == 'posix', 'Real subprocess umask runs on hosted Linux')
    def test_real_install_adapter_scopes_public_umask_to_package_children(self):
        previous = os.umask(0o077)
        try:
            private = self.base / 'adapter-private'
            private.mkdir()
            configuration = private / 'operator.conf'
            configuration.write_bytes(b'preserve private configuration')
            for platform in ('freebsd15', 'rocky10', 'debian13'):
                host = object.__new__(Host)
                host.platform, host.stage = platform, private
                package = {'version': '0.75-1'}
                identity = ['0.75-1']
                if platform == 'rocky10':
                    package['filename'] = 'liner-notes-0.75-1.el10.x86_64.rpm'
                    identity = ['0.75-1.el10', 'x86_64']
                host.packages = {'liner-notes': package}
                host.before = {'liner-notes': ['0.74.1'], 'unrelated': ['1.0']}
                host.inventory = lambda: {'liner-notes': identity, 'unrelated': ['1.0']}
                destination = private / platform
                program = (
                    'from pathlib import Path; import sys; '
                    'p=Path(sys.argv[1]); p.mkdir(); (p/"payload").write_bytes(b"package")'
                )
                # Substitute only the package executable. Exercise the actual
                # Host.install -> command -> subprocess path and permissions.
                with patch(
                    'deploy_host.package_commands',
                    return_value=[[sys.executable, '-c', program, str(destination)]],
                ):
                    host.install(self.doc)
                self.assertEqual(destination.stat().st_mode & 0o777, 0o755)
                self.assertEqual((destination / 'payload').stat().st_mode & 0o777, 0o644)
            private_child = private / 'non-package-output'
            host_command(
                [
                    sys.executable,
                    '-c',
                    'from pathlib import Path; import sys; Path(sys.argv[1]).write_bytes(b"private")',
                    str(private_child),
                ]
            )
            self.assertEqual(private_child.stat().st_mode & 0o777, 0o600)
            following = private / 'parent-output'
            following.write_bytes(b'private')
            self.assertEqual(following.stat().st_mode & 0o777, 0o600)
            self.assertEqual(private.stat().st_mode & 0o777, 0o700)
            self.assertEqual(configuration.stat().st_mode & 0o777, 0o600)
            self.assertEqual(configuration.read_bytes(), b'preserve private configuration')
            self.assertEqual(os.umask(0o077), 0o077)
        finally:
            os.umask(previous)

    @unittest.skipUnless(
        os.name == 'posix' and hasattr(socket, 'AF_UNIX'), 'POSIX link control socket'
    )
    def test_link_health_probe_uses_fixed_status_request_and_checks_identity(self):
        node = 'a' * 64
        path = self.base / 'link.sock'
        probe = {'transport': 'link-status', 'socket': str(path), 'node': node}
        with self.assertRaisesRegex(ValueError, 'reserved'):
            health_probes({'mail': probe}, readiness_seconds=0)
        with self.assertRaisesRegex(ValueError, 'Invalid link status probe'):
            health_probes({'link': dict(probe, send='pause')}, readiness_seconds=0)

        for reported_node in (node, 'b' * 64):
            requests = []
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as server:
                server.bind(str(path))
                server.listen()
                server.settimeout(3)

                def serve():
                    client, _ = server.accept()
                    with client, client.makefile('rwb') as stream:
                        requests.append(json.loads(stream.readline()))
                        stream.write(
                            json.dumps({'node': reported_node, 'protocol': 2}).encode() + b'\n'
                        )
                        stream.flush()

                thread = threading.Thread(target=serve)
                thread.start()
                # The socket in CI can be root-owned. Production requires the unprivileged owner.
                info = path.lstat()
                with patch(
                    'deploy_restore.Path.lstat',
                    return_value=SimpleNamespace(st_mode=info.st_mode, st_uid=1000),
                ):
                    if reported_node == node:
                        health_probes({'link': probe}, readiness_seconds=0)
                    else:
                        with self.assertRaisesRegex(ValueError, 'configured node'):
                            health_probes({'link': probe}, readiness_seconds=0)
                thread.join()
            path.unlink()
            self.assertEqual(requests, [{'action': 'status'}])

    def test_local_tcp_health_probe_executes(self):
        with socket.socket() as server:
            server.bind(('127.0.0.1', 0))
            server.listen()

            def serve():
                connection, _ = server.accept()
                with connection:
                    self.assertEqual(connection.recv(1024), b'READ 1\n')
                    connection.sendall(b'retained article\nNEXT PROMPT\n')

            thread = threading.Thread(target=serve)
            thread.start()
            health_probes(
                {
                    'article': {
                        'host': '127.0.0.1',
                        'port': server.getsockname()[1],
                        'exchanges': [
                            {'send': 'READ 1\n', 'expect': 'retained article'},
                            {'expect': 'NEXT PROMPT'},
                        ],
                    }
                }
            )
            thread.join(5)
            self.assertFalse(thread.is_alive())


if __name__ == '__main__':
    unittest.main()
