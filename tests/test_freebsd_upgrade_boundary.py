"""Hosted checks of the privileged jail helper; no jail/SSH/root calls."""

import ast
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import shlex
import sys
import subprocess
import tempfile
import unittest
from unittest.mock import Mock, patch
import zipfile
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'ci'))
from freebsd_upgrade_root import (
    SOURCE_HELPER,
    select_package_run,
    unpack_package,
    validate_jail_paths,
    public_failure,
    make_jail_root_searchable,
    write_door_fixture,
    published_freebsd_candidate,
)
import install_freebsd_upgrade_helper as installer


class FreshInstallChecks(unittest.TestCase):
    """Simulate the disposable jail without invoking pkg, pw or any filesystem mutation."""

    def setUp(self):
        modules = patch.dict(sys.modules, pwd=Mock(), grp=Mock())
        self.addCleanup(modules.stop)
        modules.start()
        import freebsd_jail_state as state

        self.state = state

    def test_busy_service_rejected_by_real_or_saved_identity(self):
        for identity in ('64964 0 0', '0 64964 0', '0 0 64964'):
            with self.subTest(identity=identity), self.assertRaises(AssertionError):
                self.state.require_stopped(Mock(return_value=identity), {64964})
        self.state.require_stopped(Mock(return_value='0 0 0'), {64964})

    def test_foreign_package_claim_on_retained_tree_rejected(self):
        root = '/usr/local/etc/liner-notes'
        for claims in ([root + '/operator.conf', ''], ['', root]):
            with self.subTest(claims=claims):
                query = Mock(side_effect=claims)
                with self.assertRaisesRegex(ValueError, 'Another installed package'):
                    self.state._check_retained_paths('pkg', query, [root], {}, {}, set())

    def test_last_tree_failure_stops_before_first_move_or_account_removal(self):
        class FakePath(PurePosixPath):
            mkdir = Mock()
            rename = Mock()

            def resolve(self):
                return self

        command = Mock(side_effect=['1', 'liner-ci.invalid', '0 0 0', '', 'base', '', ''])
        context = Mock()
        context.geteuid.return_value = 0
        context.path.lexists.return_value = True
        retained = Mock(side_effect=[None, ValueError('last tree refused')])
        with patch.multiple(
            self.state,
            Path=FakePath,
            __file__='/ci/source/ci/freebsd_jail_state.py',
            os=context,
            sys=Mock(platform='freebsd'),
            _fixture_accounts=Mock(return_value={'liner_notes': 64964}),
            directory_info=Mock(return_value=Mock(st_uid=0)),
            validate_retained_tree=retained,
        ):
            with self.assertRaisesRegex(ValueError, 'last tree refused'):
                self.state.fresh_install('pkg', 'candidate', '1', command, Mock(), {}, {}, set())
        self.assertEqual(
            [call.args[0].as_posix() for call in retained.call_args_list],
            ['/usr/local/etc/liner-notes', '/usr/local/share/liner-notes'],
        )
        FakePath.rename.assert_not_called()
        self.assertEqual(command.call_args.args[0], ['pkg', 'query', '-a', '%D'])


class InstalledHelpers(unittest.TestCase):
    """Cross-check fixed sources without executing either root setup script."""

    def test_installer_and_preflight_cover_the_same_helpers(self):
        tree = ast.parse((ROOT / 'ci/install_freebsd_upgrade_helper.py').read_bytes())
        (targets,) = [
            node.value
            for node in ast.walk(tree)
            if isinstance(node, ast.Assign) and getattr(node.targets[0], 'id', None) == 'targets'
        ]
        installed = [
            (ast.literal_eval(name), ast.literal_eval(path.args[0]), ast.literal_eval(mode))
            for path, name, mode in (entry.elts for entry in targets.elts)
        ]
        entry = '/usr/local/libexec/liner-notes-freebsd-upgrade-ci'
        module = '/usr/local/libexec/liner-notes-ci/selinux_root.py'
        self.assertCountEqual(
            installed,
            [('freebsd_upgrade_root.py', entry, 0o755), ('selinux_root.py', module, 0o644)],
        )
        self.assertEqual(SOURCE_HELPER, Path(module))

        workflow = (ROOT / '.github/workflows/freebsd-upgrade-acceptance.yml').read_text()
        before_start, start, _ = workflow.partition(f'sudo -n {entry}')
        self.assertTrue(start)
        pairs, check = before_start.split('for pair in ', 1)[1].split('; do', 1)
        self.assertCountEqual(
            shlex.split(pairs), [f'ci/{name}:{path}' for name, path, _ in installed]
        )
        self.assertIn('test "$actual" = "$expected"', check.split('done', 1)[0])

    def test_template_checks_all_local_inputs_against_reviewed_source(self):
        path = ROOT / 'ci/prepare_freebsd_upgrade_template.py'
        tree = ast.parse(path.read_bytes())
        expected = [
            path.name,
            'freebsd_upgrade_root.py',
            'selinux_root.py',
            'freebsd_fixture_permissions.py',
        ]
        (main,) = [
            node for node in tree.body if isinstance(node, ast.FunctionDef) and node.name == 'main'
        ]
        ownership, identity = [
            node
            for node in main.body
            if isinstance(node, ast.For) and isinstance(node.iter, ast.Tuple)
        ]
        for check in (ownership, identity):
            self.assertCountEqual(ast.literal_eval(check.iter), expected)
        self.assertEqual(ast.unparse(ownership.body[0].value.func), 'shared.trusted')
        requirement = identity.body[0].value
        self.assertEqual(ast.unparse(requirement.func), 'require')
        comparison = ast.parse(
            "(reviewed / 'ci' / name).read_bytes() == (SOURCE / 'ci' / name).read_bytes()",
            mode='eval',
        )
        self.assertEqual(ast.dump(requirement.args[0]), ast.dump(comparison.body))


class Boundary(unittest.TestCase):
    def test_published_historical_candidate_requires_stable_reviewed_ancestry(self):
        source, main = 'a' * 40, 'b' * 40
        asset = dict(name='liner-notes-0.76.2.pkg', size=1, digest='sha256:' + 'e' * 64)
        stable = dict(tag_name='v0.76.2', draft=False, prerelease=False, assets=[asset])
        compare = dict(status='ahead', merge_base_commit={'sha': source})
        with patch('freebsd_upgrade_root.fetch', side_effect=[stable, {'sha': source}, compare]):
            self.assertEqual(
                published_freebsd_candidate('v0.76.2', main, 'read-only'), (source, asset)
            )
        with patch(
            'freebsd_upgrade_root.fetch',
            side_effect=[stable, {'sha': source}, dict(compare, status='diverged')],
        ):
            with self.assertRaisesRegex(ValueError, 'ancestor'):
                published_freebsd_candidate('v0.76.2', main, 'read-only')
        invalid = dict(stable, assets=[dict(asset, digest=None)])
        with patch('freebsd_upgrade_root.fetch', side_effect=[invalid, {'sha': source}, compare]):
            with self.assertRaisesRegex(ValueError, 'package digest'):
                published_freebsd_candidate('v0.76.2', main, 'read-only')

    @unittest.skipUnless(os.name == 'posix', 'UNIX access modes run on hosted Linux')
    def test_new_public_fixture_modes_ignore_private_umask_without_exposing_data(self):
        previous = os.umask(0o077)
        try:
            with tempfile.TemporaryDirectory() as temporary:
                private = Path(temporary)
                secret = private / 'secret'
                secret.write_text('private fixture data')
                jail = private / 'jail'
                jail.mkdir(mode=0o755)
                self.assertEqual(jail.stat().st_mode & 0o777, 0o700)
                make_jail_root_searchable(jail)
                doors = jail / 'doors.conf'
                write_door_fixture(doors)
                self.assertEqual(jail.stat().st_mode & 0o777, 0o755)
                self.assertEqual(doors.stat().st_mode & 0o777, 0o644)
                self.assertIn('/usr/bin/true', doors.read_text())
                self.assertEqual(private.stat().st_mode & 0o777, 0o700)
                self.assertEqual(secret.stat().st_mode & 0o777, 0o600)
                with self.assertRaises(FileExistsError):
                    write_door_fixture(doors)
                # The process default remains private for subsequent files.
                later = private / 'later'
                later.write_text('still private')
                self.assertEqual(later.stat().st_mode & 0o777, 0o600)
        finally:
            os.umask(previous)

    @unittest.skipUnless(os.name == 'posix', 'UNIX symlink guards run on hosted Linux')
    def test_public_fixture_helpers_refuse_symlinks_and_existing_private_files(self):
        with tempfile.TemporaryDirectory() as temporary:
            private = Path(temporary)
            target = private / 'private'
            target.mkdir(mode=0o700)
            alias = private / 'alias'
            alias.symlink_to(target, target_is_directory=True)
            with self.assertRaises(ValueError):
                make_jail_root_searchable(alias)
            secret = target / 'secret'
            secret.write_text('preserve')
            secret.chmod(0o600)
            link = private / 'doors.conf'
            link.symlink_to(secret)
            with self.assertRaises(FileExistsError):
                write_door_fixture(link)
            self.assertEqual(target.stat().st_mode & 0o777, 0o700)
            self.assertEqual(secret.stat().st_mode & 0o777, 0o600)
            self.assertEqual(secret.read_text(), 'preserve')

    def test_public_failure_never_exposes_untrusted_exception_data(self):
        secret = 'private-password-and-key'
        errors = [
            ValueError(secret),
            subprocess.CalledProcessError(23, [secret], secret, secret),
            subprocess.TimeoutExpired([secret], 1, secret, secret),
        ]
        for error in errors:
            result = public_failure(
                error,
                'jail-execute',
                {'phase': 'package-update', 'type': 'AssertionError', 'detail': secret},
            )
            self.assertNotIn(secret, json.dumps(result))
            self.assertEqual(result['jail_phase'], 'package-update')
        result = public_failure(ValueError(secret), secret, {'phase': secret, 'type': secret})
        self.assertEqual(result['phase'], 'admission')
        self.assertNotIn(secret, json.dumps(result))
        self.assertEqual(public_failure(ValueError(), [], {'phase': []})['phase'], 'admission')
        self.assertEqual(
            public_failure(ValueError(), 'jail-execute', {'phase': 'link', 'type': []})[
                'jail_type'
            ],
            'Error',
        )

    def test_latest_failed_or_pr_build_never_accepted(self):
        sha = 'a' * 40
        run = dict(
            id=10,
            head_sha=sha,
            head_branch='main',
            event='push',
            run_number=1,
            run_attempt=1,
            status='completed',
            conclusion='success',
        )
        self.assertEqual(select_package_run({'workflow_runs': [run]}, sha)['id'], 10)
        for modified in (
            dict(run, event='pull_request'),
            dict(run, head_branch='feature'),
            dict(run, head_sha='b' * 40),
            dict(run, run_attempt=2, conclusion='failure'),
        ):
            with self.assertRaises(ValueError):
                select_package_run({'workflow_runs': [modified]}, sha)
        with self.assertRaises(ValueError):
            select_package_run(
                {'workflow_runs': [run, dict(run, run_attempt=2, conclusion='failure')]}, sha
            )

    def archive(self, extra=None, source='a' * 40, payload=b'pkg', expected=b'pkg'):
        manifest = {
            'platform': 'freebsd15',
            'source_sha': source,
            'packages': {
                'liner-notes': {
                    'filename': 'liner-notes-0.75.pkg',
                    'size': len(expected),
                    'sha256': hashlib.sha256(expected).hexdigest(),
                }
            },
        }
        content = io.BytesIO()
        with zipfile.ZipFile(content, 'w') as archive:
            archive.writestr('RELEASE-MANIFEST.json', json.dumps(manifest))
            archive.writestr('liner-notes-0.75.pkg', payload)
            if extra:
                entry = zipfile.ZipInfo('placeholder')
                entry.filename = extra  # preserve malformed separators on Windows too
                archive.writestr(entry, b'unsafe')
        return content.getvalue()

    def test_artifact_digest_package_hash_and_path_guards(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            content = self.archive()
            artifact = {'digest': 'sha256:' + hashlib.sha256(content).hexdigest()}
            unpack_package(content, artifact, 'a' * 40, root)
            self.assertEqual((root / 'liner-notes-0.75.pkg').read_bytes(), b'pkg')
            for invalid in (
                self.archive(extra='../outside'),
                self.archive(extra='/absolute'),
                self.archive(extra='dir\\outside'),
                self.archive(source='b' * 40),
                self.archive(payload=b'bad'),
            ):
                with self.assertRaises(ValueError):
                    unpack_package(
                        invalid,
                        {'digest': 'sha256:' + hashlib.sha256(invalid).hexdigest()},
                        'a' * 40,
                        root,
                    )
            with self.assertRaises(ValueError):
                unpack_package(content, {'digest': 'sha256:' + '0' * 64}, 'a' * 40, root)
            with self.assertRaises(ValueError):
                unpack_package(content, {}, 'a' * 40, root)

    def test_host_workflow_does_not_contact_lan_for_doc_skip(self):
        workflow = (ROOT / '.github/workflows/freebsd-upgrade-acceptance.yml').read_text()
        self.assertIn("needs.admission.outputs.execute == 'true'", workflow)
        self.assertIn('runs-on: ubuntu-24.04', workflow)
        self.assertNotIn('pull_request:', workflow)
        self.assertIn('StrictHostKeyChecking=yes', workflow)
        self.assertIn('sudo -n /usr/local/libexec/liner-notes-freebsd-upgrade-ci', workflow)
        helper = (ROOT / 'ci/freebsd_upgrade_root.py').read_text()
        tree = ast.parse(helper)
        commands = [
            [arg.value if isinstance(arg, ast.Constant) else None for arg in node.args]
            for node in ast.walk(tree)
            if isinstance(node, ast.Call)
            and isinstance(node.func, ast.Name)
            and node.func.id == 'command'
        ]
        jail = [args for args in commands if args[:2] == ['/usr/sbin/jail', '-c']]
        self.assertTrue(jail)
        for args in jail:
            self.assertIn(('vnet', 'persist'), list(zip(args, args[1:])))
            self.assertIn('allow.mount=0', args)
        normalized = ast.unparse(tree)
        self.assertNotIn("'reboot'", normalized)
        self.assertNotIn("'pkg', 'upgrade'", normalized)  # only jail executes package changes
        fixture = (ROOT / 'ci/freebsd_upgrade_jail.py').read_text()
        fixture = ast.unparse(ast.parse(fixture))
        self.assertIn("'security.jail.jailed'", fixture)
        self.assertIn("shutil.move(data, '/ci/new-data-retained')", fixture)

    @unittest.skipUnless(os.name == 'posix', 'Native symlink guards run on hosted Linux')
    def test_dangling_ci_and_dev_mount_symlinks_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / 'dev').mkdir()
            validate_jail_paths(root)
            (root / 'ci').symlink_to(root / 'absent')
            with self.assertRaises(ValueError):
                validate_jail_paths(root)
            (root / 'ci').unlink()
            (root / 'dev').rmdir()
            (root / 'dev').symlink_to('/dev', target_is_directory=True)
            with self.assertRaises(ValueError):
                validate_jail_paths(root)

    @unittest.skipUnless(os.name == 'posix', 'POSIX modes and fchmod run on hosted Linux')
    def test_initial_installer_never_overwrites_existing_content_or_modes(self):
        with tempfile.TemporaryDirectory() as temporary, patch.object(installer, 'trusted'):
            root = Path(temporary)
            target = root / 'helper'
            self.assertTrue(installer.install_file(target, b'reviewed', 0o755))
            before = target.stat()
            self.assertFalse(installer.install_file(target, b'reviewed', 0o755))
            self.assertEqual(target.stat().st_mtime_ns, before.st_mtime_ns)
            for data, mode in [(b'replacement', 0o755), (b'reviewed', 0o700)]:
                with self.assertRaises(ValueError):
                    installer.install_file(target, data, mode)
                self.assertEqual(target.read_bytes(), b'reviewed')
                self.assertEqual(target.stat().st_mode & 0o777, 0o755)
            folder = root / 'existing'
            folder.mkdir(mode=0o700)
            with self.assertRaises(ValueError):
                installer.directory(folder, 0o755)
            self.assertEqual(folder.stat().st_mode & 0o777, 0o700)


if __name__ == '__main__':
    unittest.main()
