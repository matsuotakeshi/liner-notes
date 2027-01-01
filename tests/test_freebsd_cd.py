#!/usr/bin/env python3
"""FreeBSD-only delivery contract: no network, real signatures, fake transport."""

import datetime
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'ci'))
sys.path.insert(0, str(ROOT / 'scripts'))
import deploy_policy as policy
import deploy_release as controller
from deploy_transaction import rollout
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.serialization import (
    Encoding,
    PrivateFormat,
    PublicFormat,
    NoEncryption,
)


def workflow_jobs(label, gate, published_solaris, matrix_solaris):
    step = gate[2]
    if label == 'solaris' and published_solaris:
        step = 'Build and test exact published Solaris source'
    if label == 'connectivity':
        step = 'Verify production SSH access (freebsd)'
    steps = [
        {
            'name': step,
            'conclusion': 'success',
            'completed_at': datetime.datetime.now(datetime.timezone.utc).isoformat(),
        }
    ]
    if label == 'deployment':
        steps.append(
            {
                'name': 'Restore and boot the actual BBS using a disposable unprivileged account',
                'conclusion': 'success',
            }
        )
    if label == 'selinux':
        steps.extend(
            {'name': n, 'conclusion': 'success'}
            for n in [
                'Compile the policy and its optional RPM in Rocky 10',
                'Write exact-SHA Enforcing acceptance receipt',
            ]
        )
    jobs = [{'conclusion': 'success', 'steps': steps}] * (2 if label == 'linux' else 1)
    if label == 'native' and matrix_solaris and matrix_solaris != 'missing-job':
        jobs.append(
            {
                'name': 'Native regression / solaris',
                'conclusion': 'failure' if matrix_solaris == 'failed' else 'success',
                'steps': [
                    {
                        'name': step,
                        'conclusion': 'skipped' if matrix_solaris == 'skipped' else 'success',
                    }
                ],
            }
        )
    return {'total_count': len(jobs), 'jobs': jobs}


def workflow_artifacts(run_id, gate, sha, label, matrix_solaris):
    artifacts = [
        {
            'id': run_id,
            'name': gate[3],
            'expired': False,
            'size_in_bytes': 1,
            'workflow_run': {'id': run_id, 'head_sha': sha, 'head_branch': 'main'},
        }
    ]
    if label == 'native' and matrix_solaris and matrix_solaris != 'missing-artifact':
        artifacts.append(dict(artifacts[0], id=1000 + run_id, name='native-ci-os-solaris'))
    return {'total_count': len(artifacts), 'artifacts': artifacts}


def matrix_solaris_receipt(sha, matrix_solaris):
    source = 'f' * 40 if matrix_solaris == 'wrong-sha' else sha
    suite = 'ssh' if matrix_solaris == 'wrong-suite' else 'core'
    return {
        'ok': True,
        'source_sha': source,
        'suite': suite,
        'results': [dict(target='solaris', source_sha=source, suite=suite, status='passed')],
    }


def native_receipt(sha, label, native_debian_target):
    targets = ['solaris'] if label == 'solaris' else ['freebsd', 'rocky', native_debian_target]
    return {
        'ok': True,
        'source_sha': sha,
        'results': [dict(target=t, source_sha=sha, status='passed') for t in targets],
    }


class FreeBSDDelivery(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.payload = b'CI package fixture'
        self.doc = dict(
            schema=1,
            version='0.75',
            tag='v0.75',
            source_sha='a' * 40,
            release_id=123,
            rollback_compatible=False,
            platforms={},
        )
        for platform, ext in [('freebsd15', 'pkg'), ('rocky10', 'rpm'), ('debian13', 'deb')]:
            names = (
                ['liner-notes']
                if platform == 'freebsd15'
                else ['liner-notes', 'liner-notes-web', 'liner-notes-link']
            )
            self.doc['platforms'][platform] = {
                n: dict(
                    filename=f'{n}.{ext}',
                    version='0.75',
                    size=len(self.payload),
                    sha256=hashlib.sha256(self.payload).hexdigest(),
                )
                for n in names
            }
        policy.validate_release(self.doc)
        key = Ed25519PrivateKey.generate()
        self.private = key.private_bytes(Encoding.PEM, PrivateFormat.PKCS8, NoEncryption())
        self.public = key.public_key().public_bytes(Encoding.PEM, PublicFormat.SubjectPublicKeyInfo)
        self.envelope = policy.sign(self.doc, self.private)
        self.environment = {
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
        self.branches = {'branch_policies': [{'name': 'main', 'type': 'branch'}]}
        self.approval = {
            'state': 'approved',
            'environments': [{'id': 7}],
            'user': {'id': 34602508},
            'comment': policy.approval_phrase(self.doc, 100, 2, policy.FREEBSD_TARGETS),
        }
        self.published = {
            'id': 123,
            'tag_name': 'v0.75',
            'draft': False,
            'prerelease': False,
            'assets': [{'name': 'DEPLOYMENT-MANIFEST.json'}],
        }
        self.evidence = {
            'freebsd_service_upgrade_verified': True,
            'freebsd_previous_version': '0.74.1',
        }
        self.env = {
            'GITHUB_REPOSITORY': controller.REPO,
            'GITHUB_REF': 'refs/heads/main',
            'GITHUB_EVENT_NAME': 'workflow_dispatch',
            'GITHUB_SHA': 'b' * 40,
            'GITHUB_RUN_ID': '100',
            'GITHUB_RUN_ATTEMPT': '2',
            'LN_RELEASE_PUBLIC_KEY': self.public.decode(),
            'LN_DEPLOY_AUTH_KEY': self.private.decode(),
            'ID_ED25519_LN_DEPLOY': 'fake-private-ssh-key',
        }

    def auth(self, targets=policy.FREEBSD_TARGETS):
        return policy.authorization(self.doc, 100, 2, 34602508, targets=targets)

    def test_signed_scope_cannot_be_used_on_linux_or_expanded(self):
        envelope = policy.sign(self.auth(), self.private)
        auth = policy.verify(envelope, self.public)
        policy.validate_authorization(auth, self.doc, 'srv.ysni.org')
        for host in policy.TARGETS[:2]:
            with self.assertRaises(ValueError):
                policy.validate_authorization(auth, self.doc, host)
        envelope['document']['targets'] = list(policy.TARGETS)
        with self.assertRaises(ValueError):
            policy.verify(envelope, self.public)

    def test_unknown_empty_duplicate_and_reordered_scopes_fail_before_transport(self):
        for targets in [[], ['other'], ['srv.ysni.org'] * 2, list(reversed(policy.TARGETS)), None]:
            with self.subTest(targets=targets), self.assertRaises(ValueError):
                rollout(
                    self.doc,
                    dict(self.auth(), targets=targets),
                    lambda *a: self.fail('transport'),
                    dry_run=False,
                )

    def test_freebsd_only_rollout_and_legacy_sequence(self):
        for targets in (policy.FREEBSD_TARGETS, policy.TARGETS):
            calls = []

            def apply(target, doc, auth):
                calls.append(target)
                return {'target': target, 'source_sha': doc['source_sha'], 'result': 'healthy'}

            rollout(self.doc, self.auth(targets), apply, dry_run=False)
            self.assertEqual(calls, list(targets))

    def test_dry_run_and_expired_authorization_never_contact_host(self):
        result = rollout(self.doc, self.auth(), lambda *a: self.fail('transport'))
        self.assertEqual(result, [{'target': 'srv.ysni.org', 'result': 'plan-only'}])
        auth = policy.authorization(
            self.doc, 100, 2, 34602508, now=1, targets=policy.FREEBSD_TARGETS
        )
        with self.assertRaises(ValueError):
            rollout(self.doc, auth, lambda *a: self.fail('transport'), dry_run=False)

    def test_approval_binds_scope_and_attempt(self):
        self.assertEqual(
            policy.validate_environment(
                self.environment,
                self.branches,
                [self.approval],
                self.doc,
                100,
                2,
                targets=policy.FREEBSD_TARGETS,
            ),
            34602508,
        )
        for targets, attempt in [(policy.TARGETS, 2), (policy.FREEBSD_TARGETS, 3)]:
            with self.assertRaises(ValueError):
                policy.validate_environment(
                    self.environment,
                    self.branches,
                    [self.approval],
                    self.doc,
                    100,
                    attempt,
                    targets=targets,
                )
        with self.assertRaises(ValueError):
            policy.validate_environment(
                dict(self.environment, protection_rules=[]),
                self.branches,
                [self.approval],
                self.doc,
                100,
                2,
                targets=policy.FREEBSD_TARGETS,
            )

    def api(self, path):
        if path.endswith('/releases/123'):
            return self.published
        if path.endswith('/deployment-branch-policies'):
            return self.branches
        if path.endswith('/environments/production-release'):
            return self.environment
        if path.endswith('/approvals'):
            return [self.approval]
        self.fail('Unexpected API call: ' + path)

    def download(self, argv, **kwargs):
        self.assertEqual(argv[:3], ['gh', 'release', 'download'])
        name = argv[argv.index('--pattern') + 1]
        folder = Path(argv[argv.index('--dir') + 1])
        if name == 'DEPLOYMENT-MANIFEST.json':
            (folder / name).write_text(json.dumps(self.envelope))
        else:
            self.assertIn(
                name,
                {
                    item['filename']
                    for packages in self.doc['platforms'].values()
                    for item in packages.values()
                },
            )
            (folder / name).write_bytes(self.payload)

    def run_controller(self, mode, *, transport=None, evidence=None, scope='freebsd'):
        output = self.root / 'audit.json'
        output.write_text('{}')
        args = SimpleNamespace(scope=scope, mode=mode, release_id=123, output=output)
        with (
            patch.dict(os.environ, self.env),
            patch.object(controller, 'api', side_effect=self.api),
            patch.object(controller.subprocess, 'run', side_effect=self.download),
            patch.object(
                controller,
                'fresh_evidence',
                side_effect=evidence or (lambda *a, **k: (self.evidence, self.published)),
            ) as checks,
            patch.object(
                controller, 'transport', side_effect=transport or (lambda *a: self.fail('SSH'))
            ) as ssh,
        ):
            controller.execute(args)
        return json.loads(output.read_text()), checks, ssh

    def test_controller_plan_has_no_connectivity_requirement_or_transport(self):
        report, checks, ssh = self.run_controller('plan')
        self.assertEqual(report['targets'], ['srv.ysni.org'])
        self.assertEqual(report['production_connectivity'], 'not-checked-plan-only')
        self.assertEqual(report['approval_comment'], self.approval['comment'])
        self.assertEqual(checks.call_args.kwargs, {'scope': 'freebsd', 'connectivity': False})
        ssh.assert_not_called()

    def test_apply_downloads_only_pkg_and_sends_single_host_signed_authorization(self):
        def transport(target, release, signed, folder, key):
            self.assertEqual(target, 'srv.ysni.org')
            auth = policy.verify(signed, self.public)
            self.assertEqual(auth['targets'], ['srv.ysni.org'])
            self.assertEqual(auth['freebsd_previous_version'], '0.74.1')
            policy.validate_authorization(auth, self.doc, target)
            self.assertEqual(
                sorted(p.name for p in folder.iterdir()),
                ['DEPLOYMENT-MANIFEST.json', 'liner-notes.pkg', 'ssh-key'],
            )
            return {'target': target, 'source_sha': self.doc['source_sha'], 'result': 'healthy'}

        report, checks, ssh = self.run_controller('apply', transport=transport)
        self.assertEqual(checks.call_count, 2)
        self.assertTrue(checks.call_args_list[0].kwargs['connectivity'])
        self.assertEqual(ssh.call_count, 1)
        self.assertEqual(set(report['package_hashes']), {'freebsd15'})

    def test_linux_apply_contacts_only_the_approved_host_and_uses_its_packages(self):
        for scope, host, platform in [
            ('debian', 'debian.ysni.org', 'debian13'),
            ('rocky', 'rocky.ysni.org', 'rocky10'),
        ]:
            with self.subTest(scope=scope):
                self.approval['comment'] = policy.approval_phrase(self.doc, 100, 2, (host,))

                def transport(target, release, signed, folder, key):
                    self.assertEqual(target, host)
                    auth = policy.verify(signed, self.public)
                    self.assertEqual(auth['targets'], [host])
                    for other in set(policy.TARGETS) - {host}:
                        with self.assertRaises(ValueError):
                            policy.validate_authorization(auth, self.doc, other)
                    packages = {
                        item['filename'] for item in self.doc['platforms'][platform].values()
                    }
                    self.assertEqual(
                        {p.name for p in folder.iterdir()},
                        packages | {'DEPLOYMENT-MANIFEST.json', 'ssh-key'},
                    )
                    return {
                        'target': target,
                        'source_sha': self.doc['source_sha'],
                        'result': 'healthy',
                    }

                report, checks, ssh = self.run_controller('apply', scope=scope, transport=transport)
                self.assertEqual(report['targets'], [host])
                self.assertEqual(set(report['package_hashes']), {platform})
                self.assertEqual(checks.call_args.kwargs['scope'], scope)
                self.assertEqual(ssh.call_count, 1)
                self.approval['comment'] = policy.approval_phrase(self.doc, 100, 2, policy.TARGETS)
                with self.assertRaises(ValueError):
                    self.run_controller('apply', scope=scope)

    def test_policy_provenance_pins_release_source_instead_of_new_rebuild(self):
        sha = self.doc['source_sha']
        receipt = (
            f'rocky10-selinux {sha} https://github.com/{controller.REPO}/actions/runs/7\n'.encode()
        )
        source = dict(
            id=7,
            head_sha=sha,
            head_branch='main',
            event='workflow_dispatch',
            run_number=7,
            run_attempt=2,
            status='completed',
            conclusion='success',
        )
        rebuild = dict(source, id=8, run_number=8)
        with patch.object(controller, 'artifact_blob', return_value=receipt):
            self.assertEqual(
                controller.policy_source_run({}, sha, {'workflow_runs': [source, rebuild]}, 'push'),
                7,
            )
            with self.assertRaises(ValueError):
                controller.policy_source_run({}, sha, {'workflow_runs': [rebuild]}, 'push')
        for content in (
            receipt * 2,
            receipt.replace(sha.encode(), b'0' * 40),
            receipt.replace(b'github.com', b'example.com'),
        ):
            with (
                patch.object(controller, 'artifact_blob', return_value=content),
                self.assertRaises(ValueError),
            ):
                controller.policy_source_run({}, sha, {'workflow_runs': [source, rebuild]}, 'push')

    def test_selinux_attempt_diagnostic_does_not_satisfy_native_receipt(self):
        sha = self.doc['source_sha']
        name = 'selinux-native-acceptance'
        run = {'id': 7, 'head_sha': sha}
        artifacts = {
            'total_count': 2,
            'artifacts': [dict(id=i, name=name, expired=False, workflow_run=run) for i in (1, 2)],
        }
        passing = {'source_sha': sha, 'enforcing': True, 'acceptance': 'success'}
        with patch.object(controller, 'artifact_json', side_effect=[None, passing]):
            controller.selinux_receipt(artifacts, name, run['id'], sha)
        for receipts in (
            [None, None],
            [passing, passing],
            [None, dict(passing, source_sha='0' * 40)],
        ):
            with (
                patch.object(controller, 'artifact_json', side_effect=receipts),
                self.assertRaises(ValueError),
            ):
                controller.selinux_receipt(artifacts, name, run['id'], sha)

    def test_connectivity_all_scope_cannot_substitute_and_new_failure_blocks_one_scope(self):
        def run(run_id, scope, conclusion):
            return dict(
                id=run_id,
                run_number=run_id,
                run_attempt=1,
                head_sha=self.env['GITHUB_SHA'],
                head_branch='main',
                event='workflow_dispatch',
                status='completed',
                conclusion=conclusion,
                display_title=f'Production SSH connectivity ({scope})',
            )

        document = {
            'workflow_runs': [
                run(1, 'debian', 'success'),
                run(2, 'rocky', 'success'),
                run(3, 'debian', 'failure'),
                run(4, 'all', 'success'),
            ]
        }
        for scope, wanted in [('rocky', 2), ('all', 4)]:
            selected = controller.connectivity_runs(document, scope)
            self.assertEqual(
                controller.latest_full_run(
                    selected, self.env['GITHUB_SHA'], 'workflow_dispatch', 'connectivity'
                ),
                wanted,
            )
        for scope in ('debian', 'freebsd'):
            with self.assertRaises(ValueError):
                controller.latest_full_run(
                    controller.connectivity_runs(document, scope),
                    self.env['GITHUB_SHA'],
                    'workflow_dispatch',
                    'connectivity',
                )

    def test_missing_signed_manifest_denies_apply(self):
        self.published['assets'] = []
        with self.assertRaises(ValueError):
            self.run_controller('apply')

    def test_missing_upgrade_acceptance_or_wrong_review_denies_apply(self):
        self.evidence['freebsd_service_upgrade_verified'] = False
        with self.assertRaises(ValueError):
            self.run_controller('apply')
        self.evidence['freebsd_service_upgrade_verified'] = True
        self.approval['comment'] = 'approved'
        with self.assertRaises(ValueError):
            self.run_controller('apply')

    def test_changed_final_upgrade_receipt_denies_transport(self):
        values = iter(
            [
                (self.evidence, self.published),
                (dict(self.evidence, freebsd_service_upgrade_verified=False), self.published),
            ]
        )
        with self.assertRaises(ValueError):
            self.run_controller('apply', evidence=lambda *a, **k: next(values))

    def test_connectivity_is_scope_specific_and_expires(self):
        now = datetime.datetime.now(datetime.timezone.utc)
        step = {
            'name': 'Verify production SSH access (freebsd)',
            'conclusion': 'success',
            'completed_at': now.isoformat(),
        }
        jobs = {'jobs': [{'conclusion': 'success', 'steps': [step]}]}
        controller.fresh_connectivity(jobs, now, step=step['name'])
        with self.assertRaises(ValueError):
            controller.fresh_connectivity(jobs, now)
        with self.assertRaises(ValueError):
            controller.fresh_connectivity(
                jobs, now + datetime.timedelta(hours=2), step=step['name']
            )

    def test_failed_transport_is_recorded_and_does_not_contact_linux(self):
        def failure(*args):
            self.assertEqual(args[0], 'srv.ysni.org')
            raise RuntimeError('SECRET failure')

        with self.assertRaises(ValueError):
            self.run_controller('apply', transport=failure)
        report = json.loads((self.root / 'audit.json').read_text())
        self.assertEqual(report['results'][0]['result'], 'transport-or-admission-failed')
        self.assertNotIn('SECRET', json.dumps(report))

    def _workflow_runs(self, path, runs, historical, published_solaris, bad_gate):
        workflow = path.split('/actions/workflows/')[1].split('/')[0]
        label, gate = next((k, v) for k, v in controller.GATES.items() if v[0] == workflow)
        sha = path.split('head_sha=')[1].split('&')[0]
        replay = historical and label == 'freebsd_upgrade' and sha == self.env['GITHUB_SHA']
        solaris_replay = published_solaris and label == 'solaris'
        if solaris_replay and sha != self.env['GITHUB_SHA']:
            return {'workflow_runs': []}
        run_id = len(runs) + 1
        runs[run_id] = (label, gate, sha)
        return {
            'workflow_runs': [
                {
                    'id': run_id,
                    'head_sha': sha,
                    'head_branch': 'main',
                    'display_title': (
                        'FreeBSD isolated upgrade (v0.75)'
                        if replay
                        else 'Solaris Native CI (v0.75)'
                        if solaris_replay
                        else 'Production SSH connectivity (freebsd)'
                        if label == 'connectivity'
                        else ''
                    ),
                    'event': 'workflow_dispatch' if replay or solaris_replay else gate[1],
                    'run_number': run_id,
                    'run_attempt': 1,
                    'status': 'completed',
                    'conclusion': 'failure' if label == bad_gate else 'success',
                }
            ]
        }

    def _published_solaris_receipt(self, sha, published_solaris):
        release_tag = 'v0.74' if published_solaris == 'wrong-tag' else 'v0.75'
        controller_sha = (
            'd' * 40 if published_solaris == 'wrong-controller' else self.env['GITHUB_SHA']
        )
        source = 'f' * 40 if published_solaris == 'wrong-source' else sha
        suite = 'ssh' if published_solaris == 'wrong-suite' else 'core'
        return dict(
            ok=True,
            source_sha=source,
            controller_sha=controller_sha,
            release_tag=release_tag,
            suite=suite,
            results=[dict(target='solaris', source_sha=source, suite=suite, status='passed')],
        )

    def _release_set_receipt(self, sha):
        return {
            'source_sha': sha,
            'version': '0.75',
            'platforms': {
                p: {
                    'version': '0.75',
                    'packages': {
                        n: {k: i[k] for k in ('filename', 'sha256')} for n, i in packages.items()
                    },
                }
                for p, packages in self.doc['platforms'].items()
            },
        }

    def _upgrade_receipt(self, sha, link, historical, runs, artifact, foreign_receipt):
        receipt = dict(
            source_sha=sha,
            candidate_version='0.75',
            previous_version='0.74.1',
            candidate_package_sha256=self.doc['platforms']['freebsd15']['liner-notes']['sha256'],
            revision_only_fixture=False,
            full_service_update_verified=True,
            backup_restore_verified=True,
            config_data_retained=True,
            unrelated_services_untouched=True,
            old_package_restoration_verified=True,
        )
        if link is not None:
            receipt.update(
                link_installed_daemon_verified=True, link_rc_verified=True, link_checks=link
            )
        if historical and runs[artifact['id']][2] == self.env['GITHUB_SHA']:
            receipt.update(
                previous_version='0.74.9',
                release_tag='v0.75',
                controller_sha='0' * 40 if foreign_receipt else self.env['GITHUB_SHA'],
            )
        return receipt

    def _package_receipt(self, sha, label):
        platform = {'freebsd': 'freebsd15', 'rocky': 'rocky10', 'debian': 'debian13'}[label]
        return dict(
            source_sha=sha,
            platform=platform,
            version='0.75',
            packages={
                n: {k: v for k, v in i.items() if k != 'version'}
                for n, i in self.doc['platforms'][platform].items()
            },
        )

    def evidence_fixture(
        self,
        *,
        connectivity,
        bad_gate=None,
        tag_sha=None,
        historical=False,
        foreign_receipt=False,
        native_debian_target="debian",
        matrix_solaris=None,
        published_solaris=None,
        link=None,
    ):
        paths = []
        runs = {}

        def api(path, **kwargs):
            paths.append(path)
            if path.endswith('/releases/123'):
                return self.published
            if path.endswith('/commits/v0.75'):
                return {'sha': tag_sha or self.doc['source_sha']}
            if '/actions/workflows/' in path:
                return self._workflow_runs(path, runs, historical, published_solaris, bad_gate)
            run_id = int(path.split('/actions/runs/')[1].split('/')[0])
            label, gate, sha = runs[run_id]
            if '/jobs?' in path:
                return workflow_jobs(label, gate, published_solaris, matrix_solaris)
            return workflow_artifacts(run_id, gate, sha, label, matrix_solaris)

        def artifact(artifact, basename, **kwargs):
            sha = self.doc['source_sha']
            if artifact['name'] == 'native-ci-os-solaris':
                return matrix_solaris_receipt(sha, matrix_solaris)
            label = runs[artifact['id']][0]
            if label == 'solaris' and published_solaris:
                return self._published_solaris_receipt(sha, published_solaris)
            if label in ('native', 'solaris'):
                return native_receipt(sha, label, native_debian_target)
            if label == 'selinux':
                return {'source_sha': sha, 'enforcing': True, 'acceptance': 'success'}
            if label == 'release_set':
                return self._release_set_receipt(sha)
            if label == 'freebsd_upgrade':
                return self._upgrade_receipt(sha, link, historical, runs, artifact, foreign_receipt)
            return self._package_receipt(sha, label)

        with (
            patch.dict(os.environ, self.env),
            patch.object(controller, 'api', side_effect=api),
            patch.object(controller, 'artifact_json', side_effect=artifact),
            patch.object(controller, 'trusted_release_ancestor'),
        ):
            result = controller.fresh_evidence(self.doc, scope='freebsd', connectivity=connectivity)
        return result, paths

    def test_rehearsals_do_not_infer_linux_rollback_or_mixed_version_links(self):
        checks = dict(protocol=2, bidirectional=True, reply=True, withdrawal=True, restart=True)
        (runs, _), _ = self.evidence_fixture(connectivity=False, link=checks)
        rows = runs['rehearsals']
        self.assertEqual(list(rows), list(policy.SCOPES['freebsd']))
        row = rows['srv.ysni.org']
        self.assertEqual(row['link']['run_id'], runs['freebsd_upgrade'])
        self.assertEqual(row['previous_version'], '0.74.1')
        self.assertEqual(
            row['package_sha256'], self.doc['platforms']['freebsd15']['liner-notes']['sha256']
        )
        self.assertEqual(row['mixed_versions'], 'unverified')
        self.assertEqual(row['live_health'], 'not-tested')
        for incomplete in (
            None,
            dict(checks, protocol=1),
            dict(checks, reply=1),
            dict(checks, withdrawal=False),
            dict(checks, restart=False),
        ):
            with self.subTest(link=incomplete):
                (other, _), _ = self.evidence_fixture(connectivity=False, link=incomplete)
                self.assertIsNone(other['rehearsals']['srv.ysni.org']['link'])
        (other, _), _ = self.evidence_fixture(
            connectivity=False, historical=True, foreign_receipt=True, link=checks
        )
        self.assertIsNone(other['rehearsals']['srv.ysni.org']['link'])
        self.assertEqual(other['rehearsals']['srv.ysni.org']['restore'], 'unverified')
        for name in ('debian', 'rocky'):
            (host,) = policy.SCOPES[name]
            entry = controller.rehearsal_coverage(self.doc, name, runs, {})[host]
            self.assertEqual(entry['restore'], 'unverified')
            self.assertIsNone(entry['previous_version'])
            self.assertIsNone(entry['link'])
            self.assertEqual(entry['package_run'], runs[name])

    def test_link_rehearsal_belongs_only_to_a_verified_freebsd_restore(self):
        evidence = dict(self.evidence, freebsd=10, freebsd_upgrade=11, rocky=12, debian=13)
        checks = ['bidirectional', 'reply', 'withdrawal', 'restart']
        link = dict.fromkeys(checks, True)
        link['protocol'] = 2
        full = dict(
            previous_version='0.74.1',
            link_installed_daemon_verified=True,
            link_rc_verified=True,
            link_checks=link,
        )
        (host,) = policy.SCOPES['freebsd']
        rows = controller.rehearsal_coverage(self.doc, 'all', evidence, full)
        self.assertEqual(list(rows), list(policy.SCOPES['all']))
        self.assertEqual(
            rows[host]['link'],
            dict(protocol=2, run_id=11, tests=checks, scope='two-isolated-stations-same-package'),
        )
        for target, row in rows.items():
            if target != host:
                self.assertIsNone(row['link'])
                self.assertEqual(row['restore'], 'unverified')
        for change in (
            dict(link_installed_daemon_verified=1),
            dict(link_rc_verified=1),
            dict(link_checks=dict(link, protocol=2.0)),
            dict(link_checks=dict(link, bidirectional=1)),
            dict(link_checks=['restart']),
        ):
            with self.subTest(change=change):
                altered = dict(full, **change)
                row = controller.rehearsal_coverage(self.doc, 'freebsd', evidence, altered)[host]
                self.assertIsNone(row['link'])
                self.assertEqual(row['restore'], 'isolated-old-package-and-data')
        for verified, previous in ((False, '0.74.1'), (True, None), (True, '  ')):
            with self.subTest(verified=verified, previous=previous):
                runs = dict(evidence, freebsd_service_upgrade_verified=verified)
                altered = dict(full, previous_version=previous)
                row = controller.rehearsal_coverage(self.doc, 'freebsd', runs, altered)[host]
                self.assertIsNone(row['link'])
                self.assertIsNone(row['previous_version'])
                self.assertEqual(row['restore'], 'unverified')

    def test_solaris_receipt_comes_from_the_same_matrix_run(self):
        (evidence, _), paths = self.evidence_fixture(connectivity=False, matrix_solaris='passed')
        self.assertEqual(evidence['solaris'], evidence['native'])
        self.assertFalse(any('solaris-build-test.yml' in path for path in paths))

    def test_broken_solaris_matrix_evidence_cannot_fall_back(self):
        for issue in (
            'missing-job',
            'failed',
            'skipped',
            'missing-artifact',
            'wrong-sha',
            'wrong-suite',
        ):
            with self.subTest(issue=issue), self.assertRaises(ValueError):
                self.evidence_fixture(connectivity=False, matrix_solaris=issue)

    def test_tagged_solaris_replay_cannot_override_regular_ci(self):
        original = self._workflow_runs

        def mixed_runs(path, runs, *args):
            document = original(path, runs, *args)
            if 'solaris-build-test.yml' in path:
                (regular,) = document['workflow_runs']
                regular['display_title'] = None
                replay = dict(
                    regular,
                    id=1000,
                    run_number=1000,
                    event='workflow_dispatch',
                    display_title='Solaris Native CI (v0.74)',
                    conclusion='success' if regular['conclusion'] == 'failure' else 'failure',
                )
                runs[replay['id']] = runs[regular['id']]
                document['workflow_runs'].append(replay)
            return document

        with patch.object(self, '_workflow_runs', mixed_runs):
            (evidence, _), paths = self.evidence_fixture(connectivity=False)
            self.assertNotEqual(evidence['solaris'], 1000)
            self.assertEqual(sum('solaris-build-test.yml' in path for path in paths), 1)
            with self.assertRaisesRegex(ValueError, 'most recent exact-main run'):
                self.evidence_fixture(connectivity=False, bad_gate='solaris')

    def test_tagged_solaris_run_alone_requires_reviewed_controller(self):
        original = self._workflow_runs

        def replay_only(path, runs, historical, published, bad_gate):
            if 'solaris-build-test.yml' in path and self.doc['source_sha'] in path:
                document = original(path, runs, historical, None, bad_gate)
                (run,) = document['workflow_runs']
                run.update(display_title='Solaris Native CI (v0.75)', event='workflow_dispatch')
                return document
            return original(path, runs, historical, published, bad_gate)

        with patch.object(self, '_workflow_runs', replay_only):
            _, paths = self.evidence_fixture(connectivity=False, published_solaris='passed')
        requests = [path for path in paths if 'solaris-build-test.yml' in path]
        self.assertEqual(len(requests), 2)
        self.assertIn(self.doc['source_sha'], requests[0])
        self.assertIn(self.env['GITHUB_SHA'], requests[1])

    def test_published_solaris_receipt_binds_tag_source_controller_and_suite(self):
        (evidence, _), _ = self.evidence_fixture(connectivity=False, published_solaris='passed')
        self.assertNotEqual(evidence['solaris'], evidence['native'])
        for issue in ('wrong-tag', 'wrong-source', 'wrong-controller', 'wrong-suite'):
            with self.subTest(issue=issue), self.assertRaises(ValueError):
                self.evidence_fixture(connectivity=False, published_solaris=issue)

    def test_real_evidence_plan_omits_only_connectivity_and_checks_controller(self):
        (evidence, _), paths = self.evidence_fixture(connectivity=False)
        self.assertTrue(evidence['freebsd_service_upgrade_verified'])
        self.assertIn('controller_deployment', evidence)
        self.assertNotIn('connectivity', evidence)
        self.assertFalse(any('production-ssh-smoke' in p for p in paths))
        self.assertEqual(
            set(evidence),
            (set(controller.GATES) - {'connectivity'})
            | {
                'freebsd_previous_version',
                'freebsd_service_upgrade_verified',
                'controller_deployment',
                'rehearsals',
            },
        )

    def test_native_receipt_accepts_current_debian13_name_only(self):
        self.evidence_fixture(connectivity=False, native_debian_target='debian13')
        for label in ('debian12', 'ubuntu'):
            with self.assertRaisesRegex(ValueError, 'Native OS execution evidence is incomplete'):
                self.evidence_fixture(connectivity=False, native_debian_target=label)

    def test_incomplete_upgrade_cannot_claim_a_rehearsed_restore(self):
        original = self._upgrade_receipt
        for field, value in (
            ('source_sha', 'c' * 40),
            ('candidate_package_sha256', '0' * 64),
            ('candidate_version', '0.74'),
            ('revision_only_fixture', True),
            ('full_service_update_verified', False),
            ('backup_restore_verified', False),
            ('config_data_retained', False),
            ('unrelated_services_untouched', False),
            ('old_package_restoration_verified', 1),
        ):

            def incomplete(*args, field=field, value=value):
                return {**original(*args), field: value}

            with self.subTest(field=field), patch.object(self, '_upgrade_receipt', incomplete):
                (evidence, _), _ = self.evidence_fixture(connectivity=False)
                self.assertIs(evidence['freebsd_service_upgrade_verified'], False)
                row = evidence['rehearsals'][policy.FREEBSD_TARGETS[0]]
                self.assertEqual(row['restore'], 'unverified')
                self.assertIsNone(row['previous_version'])

    def test_native_summary_success_does_not_override_an_invalid_worker_result(self):
        original = native_receipt
        for label in ('native', 'solaris'):
            for change in ({'source_sha': 'c' * 40}, {'status': 'failed'}):

                def invalid(sha, name, debian, *, label=label, change=change):
                    receipt = original(sha, name, debian)
                    if name == label:
                        receipt['results'][0].update(change)
                    return receipt

                with (
                    self.subTest(label=label, change=change),
                    patch(__name__ + '.native_receipt', invalid),
                    self.assertRaisesRegex(ValueError, 'execution evidence is incomplete'),
                ):
                    self.evidence_fixture(connectivity=False)

    def test_published_upgrade_receipt_binds_reviewed_controller(self):
        (evidence, _), _ = self.evidence_fixture(connectivity=False, historical=True)
        self.assertTrue(evidence['freebsd_service_upgrade_verified'])
        self.assertEqual(evidence['freebsd_previous_version'], '0.74.9')
        (evidence, _), _ = self.evidence_fixture(
            connectivity=False, historical=True, foreign_receipt=True
        )
        self.assertFalse(evidence['freebsd_service_upgrade_verified'])

    def test_real_evidence_apply_requires_freebsd_connectivity(self):
        (evidence, _), paths = self.evidence_fixture(connectivity=True)
        self.assertIn('connectivity', evidence)
        self.assertTrue(any('production-ssh-smoke' in p for p in paths))

    def test_real_evidence_failed_ci_and_changed_tag_are_rejected(self):
        for gate in ('native', 'freebsd', 'freebsd_upgrade', 'connectivity'):
            with self.subTest(gate=gate), self.assertRaises(ValueError):
                self.evidence_fixture(connectivity=True, bad_gate=gate)
        with self.assertRaises(ValueError):
            self.evidence_fixture(connectivity=False, tag_sha='f' * 40)
        self.published['prerelease'] = True
        with self.assertRaises(ValueError):
            self.evidence_fixture(connectivity=False)


if __name__ == '__main__':
    unittest.main()
