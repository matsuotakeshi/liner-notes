#!/usr/bin/env python3
"""Real Git histories and workflow contracts for documentation-only CI."""

import ast
import hashlib
import io
import json
import os
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile
import yaml

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'ci'))
from change_scope import classify, documentation, transfer_soak
from native_receipts import matrix_for
import package_reuse


class HistoryTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.repo = Path(self.tmp.name)
        self.git('init', '-q')
        self.git('config', 'user.name', 'CI scope test')
        self.git('config', 'user.email', 'ci-scope@example.invalid')
        self.git('config', 'core.autocrlf', 'false')
        self.write('docs/guide.md', 'guide\n')
        self.write('src/test.c', 'code\n')
        self.write('docs/manual/manifest.json', '{"version": "0.77"}')
        self.base = self.commit()

    def git(self, *args):
        return (
            subprocess.check_output(['git', '-C', str(self.repo), *args], stderr=subprocess.PIPE)
            .decode()
            .strip()
        )

    def write(self, path, text):
        p = self.repo / path
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding='utf-8')

    def commit(self):
        self.git('add', '-A')
        self.git('-c', 'commit.gpgsign=false', 'commit', '-qm', 'scope fixture')
        return self.git('rev-parse', 'HEAD')

    def push(self, base=None, head=None, ref='refs/heads/main'):
        return classify(
            self.repo,
            'push',
            {'before': base or self.base, 'after': head or self.git('rev-parse', 'HEAD')},
            ref,
        )

    def test_documentation_and_help_only(self):
        self.write('README.md', 'intro')
        self.write('help/ja/read.txt', 'help')
        self.write('docs/manual/manifest.json', '{"version": "0.77", "title": "Manual"}')
        self.write('docs/development/manual-consolidation/source-lock.json', '{}')
        self.commit()
        result = self.push()
        self.assertFalse(result['build'])
        self.assertIs(result['numbered_release'], False)

    def test_version_change_is_full_verification_for_push_and_pr(self):
        self.write('docs/manual/manifest.json', '{"version": "0.78"}')
        self.commit()
        self.write('docs/guide.md', 'last commit is documentation only')
        head = self.commit()
        event = {'pull_request': {'base': {'sha': self.base}, 'head': {'sha': head}}}
        for result in (
            self.push(),
            classify(self.repo, 'pull_request', event, 'refs/pull/1/merge'),
        ):
            self.assertIs(result['numbered_release'], True)
            self.assertTrue(result['build'])
            self.assertEqual(result['reason'], 'numbered-release')

    def test_isolated_package_scope_and_mixed_source_fallback(self):
        self.write('debian/rules', 'changed')
        self.commit()
        result = self.push()
        self.assertEqual(result['domain'], 'debian')
        self.assertTrue(result['build'])
        selected = matrix_for('merge', result['domain'])['include']
        self.assertEqual({row['target'] for row in selected}, {'debian13', 'debian12-i386'})
        with self.assertRaises(ValueError):
            matrix_for('release', result['domain'])
        self.write('src/test.c', 'shared source changed too')
        self.commit()
        self.assertEqual(self.push()['domain'], 'full')

    def test_peer_packaging_inputs_are_absent_from_the_actual_build_tree(self):
        self.write('.gitignore', '/docs/book/\n')
        self.write('debian/rules', 'debian build')
        self.write('linux/rpm/liner-notes.spec', 'rocky build')
        self.commit()
        self.write('docs/book/index.html', 'manual')
        with (
            tempfile.TemporaryDirectory() as folder,
            patch.object(package_reuse, 'ROOT', self.repo),
        ):
            root = Path(folder)
            package_reuse.stage('rocky10', root / 'rpm-before')
            package_reuse.stage('debian13', root / 'deb-before')
            self.write('debian/rules', 'new debian build')
            self.commit()
            package_reuse.stage('rocky10', root / 'rpm-after')
            package_reuse.stage('debian13', root / 'deb-after')
            self.assertFalse((root / 'rpm-before/debian/rules').exists())
            self.assertFalse((root / 'deb-before/linux/rpm/liner-notes.spec').exists())
            self.assertEqual(
                package_reuse.source_fingerprint(root / 'rpm-before'),
                package_reuse.source_fingerprint(root / 'rpm-after'),
            )
            self.assertNotEqual(
                package_reuse.source_fingerprint(root / 'deb-before'),
                package_reuse.source_fingerprint(root / 'deb-after'),
            )

    def test_invalid_version_change_does_not_select_a_profile(self):
        self.write('docs/manual/manifest.json', '{"version": "invalid"}')
        self.commit()
        result = self.push()
        self.assertTrue(result['build'])
        self.assertIsNone(result['numbered_release'])

    def test_allowlist_does_not_cover_code_configuration_or_unknown_files(self):
        for path in [
            'docs/tool.py',
            'scripts/manual/build.py',
            'src/README.md',
            'Makefile',
            'limits.conf',
            'banner.txt',
            'webui/templates/index.html',
            '.github/workflows/linux.yml',
            'ci/change_scope.py',
            'tests/test_ci_scope.py',
            'docs/manual/settings.conf',
            'docs/manual/unknown.json',
            '../README.md',
        ]:
            with self.subTest(path=path):
                self.assertFalse(documentation(path))

    def test_mixed_and_multi_commit_push(self):
        self.write('src/test.c', 'changed code')
        self.commit()
        self.write('docs/guide.md', 'last commit only docs')
        self.commit()
        self.assertTrue(self.push()['build'])

    def test_package_readback_scope_docs_then_ci_or_runtime(self):
        self.write('CHANGELOG.md', 'documentation-only package notes')
        docs_head = self.commit()
        self.assertFalse(self.push()['build'])
        for path in ['.github/workflows/freebsd-package-lint.yml', 'src/test.c']:
            with self.subTest(path=path):
                self.git('reset', '--hard', docs_head)
                self.write(path, 'requires real package-menu build and test')
                self.commit()
                self.assertTrue(self.push()['build'])

    def test_more_than_api_path_limit(self):
        for n in range(310):
            self.write(f'docs/{n:04}.md', 'documentation')
        self.write('z-runtime.c', 'not documentation')
        self.commit()
        result = self.push()
        self.assertEqual(len(result['files']), 311)
        self.assertTrue(result['build'])

    def test_deletion(self):
        (self.repo / 'docs/guide.md').unlink()
        self.commit()
        self.assertFalse(self.push()['build'])
        (self.repo / 'src/test.c').unlink()
        self.commit()
        self.assertTrue(self.push()['build'])

    def test_rename_code_into_docs_still_requires_build(self):
        self.git('mv', 'src/test.c', 'docs/old-code.md')
        self.commit()
        self.assertTrue(self.push()['build'])

    def test_rename_docs_outside_allowlist_requires_build(self):
        self.git('mv', 'docs/guide.md', 'guide.conf')
        self.commit()
        self.assertTrue(self.push()['build'])

    def test_rename_documentation(self):
        self.git('mv', 'docs/guide.md', 'docs/new guide.md')
        self.commit()
        self.assertFalse(self.push()['build'])

    def test_executable_or_symlink_is_not_plain_documentation(self):
        blob = self.git('rev-parse', 'HEAD:docs/guide.md')
        for mode in ['100755', '120000']:
            self.git('update-index', '--cacheinfo', f'{mode},{blob},docs/guide.md')
            self.git('-c', 'commit.gpgsign=false', 'commit', '-qm', 'mode')
            self.assertTrue(self.push()['build'])

    def test_unknown_range_empty_diff_manual_and_release_force_full(self):
        self.assertTrue(self.push()['build'])
        self.write('docs/guide.md', 'doc update')
        self.commit()
        for base in ['0' * 40, 'f' * 40, '--bad-ref']:
            self.assertTrue(self.push(base=base)['build'])
        self.assertTrue(self.push(head=self.base)['build'])
        self.assertTrue(self.push(ref='refs/heads/release/0.75')['build'])
        self.assertTrue(self.push(ref='refs/tags/v0.75')['build'])
        for event in ['workflow_dispatch', 'workflow_run', 'schedule', 'unknown']:
            self.assertTrue(classify(self.repo, event, {}, 'refs/heads/main')['build'])

    def test_pr_uses_merge_base_not_advanced_target_changes(self):
        self.git('checkout', '-qb', 'feature')
        self.write('docs/guide.md', 'feature docs')
        head = self.commit()
        self.git('checkout', '--detach', self.base)
        self.write('src/test.c', 'unrelated target code')
        target = self.commit()
        self.git('checkout', 'feature')
        event = {'pull_request': {'base': {'sha': target}, 'head': {'sha': head}}}
        self.assertFalse(classify(self.repo, 'pull_request', event, 'refs/pull/1/merge')['build'])
        self.write('src/test.c', 'feature code')
        event['pull_request']['head']['sha'] = self.commit()
        self.assertTrue(classify(self.repo, 'pull_request', event, 'refs/pull/1/merge')['build'])


class ReuseTests(unittest.TestCase):
    def test_input_fingerprint_binds_source_mode_and_bytes(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            source = root / 'source.c'
            source.write_text('original')
            before = package_reuse.source_fingerprint(root)
            source.write_text('changed')
            self.assertNotEqual(before, package_reuse.source_fingerprint(root))

    def test_reuse_records_original_sha_and_rejects_environment_mismatch(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            previous = root / 'origin.json'
            origin = {'platform': 'debian13', 'source_sha': 'a' * 40, 'input_sha256': 'c' * 64}
            package_reuse.write_json(previous, origin)
            package_reuse.write_json(root / '.inputs.json', {'key': 'b' * 64})
            with self.assertRaisesRegex(ValueError, 'inputs changed'):
                package_reuse.reuse('debian13', previous, root)
            self.assertFalse((root / 'REUSED.json').exists())
            package_reuse.write_json(root / '.inputs.json', {'key': 'c' * 64})
            with patch.dict(os.environ, SOURCE_SHA='b' * 40, RUN_ATTEMPT='2'):
                package_reuse.reuse('debian13', previous, root)
            receipt = package_reuse.read_json(root / 'REUSED.json')
            self.assertEqual(receipt['origin'], origin)
            self.assertEqual(receipt['evaluation_sha'], 'b' * 40)
            self.assertEqual(receipt['evaluation_attempt'], 2)

    def test_download_verifies_digest_before_opening_archive(self):
        for entry in ('BUILD-INPUTS.json', '../payload'):
            data = io.BytesIO()
            with zipfile.ZipFile(data, 'w') as bundle:
                bundle.writestr(entry, '{}')
            payload = data.getvalue()
            item = {
                'id': 25,
                'size_in_bytes': len(payload),
                'digest': 'sha256:' + hashlib.sha256(payload).hexdigest(),
            }
            with self.subTest(entry=entry), tempfile.TemporaryDirectory() as folder:
                root = Path(folder)
                with patch.object(
                    package_reuse, 'api', side_effect=lambda path, stdout: stdout.write(payload)
                ):
                    with self.assertRaisesRegex(ValueError, 'digest mismatch'):
                        package_reuse.extract_artifact(
                            dict(item, digest='sha256:' + 'a' * 64), root
                        )
                    self.assertFalse(list(root.iterdir()))
                    if entry.startswith('..'):
                        with self.assertRaisesRegex(ValueError, 'Unsafe'):
                            package_reuse.extract_artifact(item, root)
                    else:
                        package_reuse.extract_artifact(item, root)
                        self.assertEqual(package_reuse.read_json(root / entry), {})


def workflow(name):
    return yaml.load(
        (ROOT / '.github/workflows' / name).read_text(encoding='utf-8'), Loader=yaml.BaseLoader
    )


class WorkflowTests(unittest.TestCase):
    def test_standalone_hosted_checks_keep_pr_and_manual_without_main_duplicate(self):
        for name in ('ci-scope-checks.yml', 'shared-visibility.yml', 'native-ci-lint.yml'):
            with self.subTest(workflow=name):
                triggers = workflow(name)['on']
                self.assertEqual(set(triggers), {'pull_request', 'workflow_dispatch'})

    def test_deployment_dependencies_keep_their_expected_events(self):
        # Read the real admission table without importing deployment code or using the network.
        module = ast.parse((ROOT / 'ci/deploy_release.py').read_text(encoding='utf-8'))
        gates = next(
            ast.literal_eval(node.value)
            for node in module.body
            if isinstance(node, ast.Assign)
            and any(
                isinstance(target, ast.Name) and target.id == 'GATES' for target in node.targets
            )
        )
        for name, event, step, _artifact in gates.values():
            with self.subTest(workflow=name):
                definition = workflow(name)
                triggers = definition['on']
                if event == 'schedule' and name == 'solaris-build-test.yml':
                    # Historical admission accepts daily receipts from older commits.
                    self.assertEqual(set(triggers), {'workflow_dispatch'})
                else:
                    self.assertIn(event, triggers)
                if event == 'push':
                    self.assertIn('main', triggers[event]['branches'])
                if step is not None:
                    names = [
                        s.get('name', '')
                        for job in definition['jobs'].values()
                        for s in job.get('steps', [])
                    ]
                    if name == 'production-ssh-smoke.yml':
                        # This workflow selects its full or per-host label at runtime.
                        self.assertTrue(any(repr(step) in value for value in names))
                    else:
                        self.assertIn(step, names)

    def test_apparmor_acceptance_acquires_debian_before_running_the_helper(self):
        job = workflow('debian-apparmor.yml')['jobs']['accept']
        step = next(s for s in job['steps'] if s.get('name') == 'Inspect the approved Debian VM')
        code = step['run'].split("python3 - <<'PY'\n", 1)[1].rsplit('\nPY', 1)[0]
        body = ast.parse(code).body
        scope = next(node for node in body if isinstance(node, ast.With))
        self.assertEqual(
            ast.unparse(body[body.index(scope) - 1]),
            "require_trusted_main(os.environ, os.environ['GITHUB_SHA'], head)",
        )
        self.assertEqual(ast.unparse(scope.items[0].context_expr), "vm_scope('debian13')")
        self.assertIn('ci/debian-apparmor-acceptance.sh', ast.unparse(scope))

    def test_manual_avoids_feature_push_duplicate_and_keeps_release_builds(self):
        triggers = workflow('manual.yml')['on']
        self.assertIn('pull_request', triggers)
        self.assertIn('workflow_dispatch', triggers)
        self.assertEqual(
            triggers['push'], {'branches': ['main', 'linux-support', 'release/**'], 'tags': ['*']}
        )

    def test_package_source_checks_keep_lightweight_and_gate_real_build(self):
        doc = workflow('freebsd-package-lint.yml')
        self.assertEqual(doc['jobs']['changes']['uses'], './.github/workflows/change-scope.yml')
        job = doc['jobs']['source-check']
        self.assertEqual(job['needs'], 'changes')
        self.assertNotIn('if', job)  # Documentation still receives source checks.
        steps = {step.get('name'): step for step in job['steps']}
        self.assertNotIn('if', steps['Validate packaging script and artifact manifest'])
        readback = steps['Verify real installed-menu package readback']
        self.assertEqual(readback['if'], "${{ needs.changes.outputs.build == 'true' }}")
        self.assertIn('runtime dbconvert', readback['run'])
        self.assertIn(
            'python3 tests/test_package_menu_flow.py ./runtime ./dbconvert', readback['run']
        )

    @unittest.skipUnless(os.name == 'posix', 'Workflow gates use bash on GitHub-hosted Linux')
    def test_required_gates_execute_fail_closed(self):
        scripts = {
            'linux': workflow('linux.yml')['jobs']['linux']['steps'][0]['run'],
            'native': workflow('multi-os-ci.yml')['jobs']['release-gate']['steps'][0]['run'],
        }
        with tempfile.TemporaryDirectory() as folder:
            for name, script in scripts.items():
                for scope, build, native, ok in [
                    ('success', 'true', 'success', True),
                    ('success', 'false', 'skipped', True),
                    ('failure', 'false', 'skipped', False),
                    ('cancelled', 'true', 'success', False),
                    ('success', '', 'skipped', False),
                    ('success', 'true', 'skipped', name == 'linux'),
                    ('success', 'false', 'success', name == 'linux'),
                    ('success', 'true', 'failure', name == 'linux'),
                ]:
                    with self.subTest(name=name, scope=scope, build=build, native=native):
                        plan = 'skipped' if build == 'false' else 'success'
                        env = dict(
                            os.environ,
                            SCOPE_RESULT=scope,
                            BUILD=build,
                            PLAN_RESULT=plan,
                            NATIVE_RESULT=native,
                            GITHUB_STEP_SUMMARY=str(Path(folder) / 'summary'),
                        )
                        run = subprocess.run(
                            ['bash', '-e', '-c', script], env=env, capture_output=True
                        )
                        self.assertEqual(run.returncode == 0, ok, run.stderr)

    @unittest.skipUnless(os.name == 'posix', 'The planner runs in bash on GitHub-hosted Linux')
    def test_numbered_push_selects_the_full_release_matrix(self):
        plan = workflow('multi-os-ci.yml')['jobs']['plan']['steps'][1]['run']
        with tempfile.TemporaryDirectory() as folder:
            output = Path(folder) / 'output'
            for event, numbered, requested, expected, count in [
                ('push', 'true', '', 'release', 17),
                ('push', 'false', '', 'merge', 7),
                ('workflow_dispatch', 'unknown', 'release', 'release', 17),
                ('workflow_dispatch', 'unknown', 'merge', 'merge', 7),
                ('push', 'unknown', '', None, 0),
            ]:
                with self.subTest(event=event, numbered=numbered, requested=requested):
                    output.unlink(missing_ok=True)
                    env = dict(
                        os.environ,
                        GITHUB_EVENT_NAME=event,
                        NUMBERED_RELEASE=numbered,
                        REQUESTED_PROFILE=requested,
                        GITHUB_OUTPUT=str(output),
                        GITHUB_STEP_SUMMARY=str(Path(folder) / 'summary'),
                    )
                    run = subprocess.run(
                        ['bash', '-c', plan], cwd=ROOT, env=env, capture_output=True
                    )
                    if expected is None:
                        self.assertNotEqual(run.returncode, 0)
                        self.assertFalse(output.exists())
                    else:
                        self.assertEqual(run.returncode, 0, run.stderr)
                        fields = dict(
                            line.split('=', 1) for line in output.read_text().splitlines()
                        )
                        self.assertEqual(fields['profile'], expected)
                        self.assertEqual(len(json.loads(fields['matrix'])['include']), count)

    def test_all_automatic_builds_share_the_classifier(self):
        for name, job in [
            ('linux.yml', 'linux'),
            ('rocky-package.yml', 'build-rpm'),
            ('debian-package.yml', 'build-deb'),
            ('freebsd-package.yml', 'package'),
            ('multi-os-ci.yml', 'native'),
            ('shared-visibility.yml', 'integration'),
        ]:
            doc = workflow(name)
            self.assertEqual(doc['jobs']['changes']['uses'], './.github/workflows/change-scope.yml')
            dependencies = ['changes', 'plan'] if name == 'multi-os-ci.yml' else 'changes'
            self.assertEqual(doc['jobs'][job]['needs'], dependencies)
            if 'pull_request' in doc['on']:
                self.assertFalse(doc['on']['pull_request'])  # no workflow path filter
            if name != 'linux.yml':
                self.assertIn("needs.changes.outputs.build == 'true'", doc['jobs'][job]['if'])

    def test_self_hosted_jobs_require_main_before_runner_assignment(self):
        for path in (ROOT / '.github/workflows').glob('*.yml'):
            for name, job in workflow(path.name)['jobs'].items():
                if 'self-hosted' in job.get('runs-on', []):
                    with self.subTest(workflow=path.name, job=name):
                        guard = job.get('if', '').removeprefix('${{').removesuffix('}}').strip()
                        self.assertIn(
                            "github.ref == 'refs/heads/main'",
                            [part.strip() for part in guard.split('&&')],
                        )
                        self.assertNotIn('||', guard)

    def test_required_rocky_context_fails_on_scope_failure(self):
        job = workflow('linux.yml')['jobs']['linux']
        self.assertEqual(job['if'], '${{ !cancelled() }}')
        self.assertEqual(job['strategy']['matrix']['image'], ['rockylinux/rockylinux:9'])
        guard = job['steps'][0]['run']
        self.assertIn('test "$SCOPE_RESULT" = success', guard)
        self.assertIn('case "$BUILD" in true|false)', guard)
        self.assertIn("needs.changes.outputs.build == 'true'", job['steps'][-1]['if'])

    def test_sustained_transfer_scope(self):
        def required(*paths, build=True, numbered=False):
            return transfer_soak(dict(build=build, numbered_release=numbered, files=paths))

        self.assertFalse(required("docs/manual/transfer-admin.md", build=False))
        self.assertFalse(required("src/session_ui.c"))
        self.assertTrue(required("src/session_ui.c", numbered=True))
        self.assertTrue(required(numbered=None))
        self.assertTrue(required())
        for path in (
            "tests/test_zmodem.py",
            "scripts/build-lrzsz.py",
            "scripts/transfer_spool.py",
            "src/zhost.c",
            ".github/workflows/linux.yml",
            "ci/change_scope.py",
        ):
            self.assertTrue(required(path), path)
        job = workflow("linux.yml")["jobs"]["zmodem-soak"]
        self.assertIn("needs.changes.outputs.transfer_soak != 'false'", job["if"])
        self.assertEqual(
            workflow("change-scope.yml")["jobs"]["scope"]["outputs"]["transfer_soak"],
            "${{ steps.classify.outputs.transfer_soak }}",
        )

    def test_pr_only_cancellation_preserves_main_evidence(self):
        for name in (
            'linux.yml',
            'rocky-package.yml',
            'debian-package.yml',
            'shared-visibility.yml',
            'deployment-safety.yml',
            'manual.yml',
        ):
            concurrency = workflow(name)['concurrency']
            self.assertEqual(
                concurrency['cancel-in-progress'], "${{ github.event_name == 'pull_request' }}"
            )
            self.assertEqual(
                concurrency['group'],
                '${{ github.workflow }}-${{ github.event.pull_request.number || github.ref }}',
            )

    def test_manual_still_runs_and_release_set_uses_same_run_receipt(self):
        self.assertIn('manual', workflow('manual.yml')['jobs'])
        doc = workflow('release-set.yml')
        steps = doc['jobs']['changes']['steps']
        self.assertEqual(steps[0]['with']['run-id'], '${{ github.event.workflow_run.id }}')
        self.assertEqual(steps[0]['with']['name'], 'ci-change-scope')
        self.assertIn("receipt['source_sha'] == os.environ['SOURCE_SHA']", steps[1]['run'])
        verify = doc['jobs']['verify']
        self.assertIn("needs.changes.outputs.build == 'true'", verify['if'])
        self.assertIn("receipt['numbered_release']", steps[1]['run'])
        audit = next(s for s in verify['steps'] if s.get('id') == 'audit')
        self.assertIn(
            "needs.changes.outputs.numbered_release == 'true'", audit['env']['REQUIRE_FLEET']
        )
        self.assertIn('"Multi-OS Native CI (auto)"', audit['run'])
        self.assertIn(
            'verify-release candidates/release-fleet/release-fleet.json "$SOURCE_SHA"', audit['run']
        )

    @unittest.skipUnless(
        os.name == 'posix' and shutil.which('jq'), 'Release collection uses Bash and jq'
    )
    def test_release_fleet_lookup_accepts_automatic_and_manual_release_runs(self):
        sha = 'a' * 40
        auto = dict(
            head_sha=sha,
            head_branch='main',
            event='push',
            display_title='Multi-OS Native CI (auto)',
            id=11,
            run_number=11,
            run_attempt=1,
            conclusion='success',
        )
        manual = dict(
            auto,
            event='workflow_dispatch',
            display_title='Multi-OS Native CI (release)',
            id=12,
            run_number=12,
            conclusion='failure',
        )
        non_release = dict(manual, display_title='Multi-OS Native CI (merge)', id=13, run_number=13)
        other_sha = dict(auto, head_sha='b' * 40, id=14, run_number=14)
        lookup = (
            'set -euo pipefail; gh() { printf "%s" "$RUNS"; }; source ci/release_collect.sh; '
            'latest_platform_run "multi-os-ci.yml" "Multi-OS Native CI (release)" "Multi-OS Native CI (auto)"'
        )
        for runs, expected in [
            ([auto, non_release, other_sha], '11 success 1'),
            ([auto, manual, non_release], '12 failure 1'),
        ]:
            with self.subTest(expected=expected):
                env = dict(
                    os.environ,
                    SOURCE_SHA=sha,
                    GITHUB_REPOSITORY='example/project',
                    RUNS=json.dumps({'workflow_runs': runs}),
                )
                result = subprocess.check_output(
                    ['bash', '-c', lookup], cwd=ROOT, env=env, text=True
                )
                self.assertEqual(result.strip(), expected)

    def test_native_skips_only_when_scope_succeeds_and_explicitly_says_false(self):
        job = workflow('multi-os-ci.yml')['jobs']['release-gate']
        self.assertEqual(job['needs'], ['changes', 'plan', 'native'])
        verify = next(
            s for s in job['steps'] if s.get('name', '').startswith('Verify all OS receipts')
        )
        self.assertEqual(verify['env']['PROFILE'], "${{ needs.plan.outputs.profile }}")
        self.assertEqual(job['steps'][-1]['if'], "${{ needs.plan.outputs.profile == 'release' }}")
        script = job['steps'][0]['run']
        self.assertIn('test "$SCOPE_RESULT" = success', script)
        self.assertIn('test "$NATIVE_RESULT" = skipped', script)
        self.assertIn('test "$BUILD" = true', script)
        self.assertIn('test "$NATIVE_RESULT" = success', script)


if __name__ == '__main__':
    unittest.main()
