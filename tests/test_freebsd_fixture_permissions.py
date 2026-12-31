"""Real filesystem/child-process checks; hosted root uses private temp trees."""

from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import stat
import subprocess
import sys
import tempfile
import unittest
from liner_test_paths import ROOT

sys.path.insert(0, str(ROOT / 'ci'))
from freebsd_fixture_permissions import (
    package_install_argv,
    repair_legacy_sbin,
    restore_fixture_ownership,
)
from freebsd_jail_samples import (
    check_other_owners,
    package_directories,
    rollback_samples,
    validate_retained_tree,
)


@unittest.skipUnless(os.name == 'posix', 'POSIX modes run on hosted Linux')
class DisplayPermissions(unittest.TestCase):
    def test_restore_preserves_secret_owner_without_following_links(self):
        from unittest.mock import patch

        with tempfile.TemporaryDirectory() as tmp:
            data = Path(tmp) / 'station'
            data.mkdir()
            secret, board = data / 'private-key-fixture', data / 'notes'
            secret.touch(mode=0o600)
            board.touch()
            before = {str(secret): (0, 64964, 0o600, 'digest')}
            with patch('freebsd_fixture_permissions.os.chown') as chown:
                restore_fixture_ownership(data, (64964, 64964), before)
                chown.assert_any_call(secret, 0, 64964, follow_symlinks=False)
                chown.assert_any_call(board, 64964, 64964, follow_symlinks=False)
                self.assertEqual(chown.call_count, 3)
                (data / 'indirect').symlink_to(secret)
                with self.assertRaises(ValueError):
                    restore_fixture_ownership(data, (64964, 64964), before)

    def test_private_bootstrap_umask(self):
        sys.path.insert(0, str(ROOT / 'scripts'))
        from previous_freebsd_package import display_fixture

        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            local = root / 'display-local'
            previous = os.umask(0o077)
            try:
                files = display_fixture(local)
            finally:
                os.umask(previous)
            self.assertEqual(stat.S_IMODE(root.stat().st_mode), 0o700)
            for path in files:
                self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o644)
                for parent in path.parents:
                    if parent == root:
                        break
                    self.assertEqual(stat.S_IMODE(parent.stat().st_mode), 0o755)


class RollbackSamples(unittest.TestCase):
    @staticmethod
    def manifest(samples):
        prefix = '/usr/local/'
        return {
            'name': 'liner-notes',
            'origin': 'comms/liner-notes',
            'prefix': '/usr/local',
            'directories': {},
            'files': {prefix + path: {'sum': checksum} for path, checksum in samples.items()},
            'lua_scripts': {'post-install': ['-- args: ' + path + '\n' for path in samples]},
        }

    def test_only_changed_copies_and_candidate_only_samples_are_admitted(self):
        shared = 'etc/liner-notes/web/templates/index.html.sample'
        new = 'share/liner-notes/help/ja/wwiv.txt.sample'
        same = 'share/liner-notes/help/en/mail.txt.sample'
        removed = 'etc/liner-notes/retired.conf.sample'
        old = self.manifest({shared: 'old', same: 'same', removed: 'removed'})
        candidate = self.manifest({shared: 'new', new: 'new', same: 'same'})
        candidate['files']['/usr/local/' + same] = 'same'  # compact pkg metadata
        blobs = {'/usr/local/' + shared: b'new template', '/usr/local/' + new: b'new help'}
        expected = {}
        for source, data in blobs.items():
            expected[source.removesuffix('.sample')] = (len(data), hashlib.sha256(data).hexdigest())
        expected['/usr/local/' + new] = expected['/usr/local/' + new.removesuffix('.sample')]
        self.assertEqual(rollback_samples(old, candidate, blobs.__getitem__), expected)

    def test_unregistered_samples_other_trees_and_two_argument_declarations_are_excluded(self):
        paths = [
            'etc/liner-notes/unregistered.conf.sample',
            'etc/liner-notes-more/x.sample',
            'share/liner-notes/../elsewhere/x.sample',
            '/usr/local/etc/liner-notes/x.sample',
            'etc/liner-notes/target.conf.sample',
        ]
        candidate = self.manifest(dict.fromkeys(paths, 'new'))
        candidate['lua_scripts']['post-install'].pop(0)
        candidate['lua_scripts']['post-install'][-1] = '-- args: ' + paths[-1] + ' etc/rc.d/other'
        self.assertEqual(rollback_samples(self.manifest({}), candidate, {}.__getitem__), {})

    def test_package_identity_and_collisions_with_real_payload_fail_closed(self):
        path = 'etc/liner-notes/settings.conf.sample'
        for field, value in [
            ('name', 'other'),
            ('origin', 'local/liner-notes'),
            ('prefix', '/opt'),
        ]:
            with self.subTest(field=field):
                candidate = self.manifest({path: 'new'})
                candidate[field] = value
                with self.assertRaises(ValueError):
                    rollback_samples(self.manifest({}), candidate, {}.__getitem__)
        for owner in ['old', 'candidate']:
            with self.subTest(payload_owner=owner):
                packages = {'old': self.manifest({}), 'candidate': self.manifest({path: 'new'})}
                packages[owner]['files']['/usr/local/' + path.removesuffix('.sample')] = 'payload'
                with self.assertRaises(ValueError):
                    rollback_samples(packages['old'], packages['candidate'], {}.__getitem__)

    def test_other_package_ownership_uses_component_boundaries(self):
        root = '/usr/local/share/liner-notes'
        check_other_owners([root], ['/usr/local/share', root + '-other/help/foo'])
        for entry in [root, root + '/help', root + '/help/ja/wwiv.txt']:
            with self.subTest(entry=entry), self.assertRaises(ValueError):
                check_other_owners([root], [entry])

    def test_verified_directories_include_explicit_entries_and_registered_file_parents(self):
        old = self.manifest({})
        candidate = self.manifest({'share/liner-notes/help/ja/wwiv.txt.sample': 'new'})
        old_dir = PurePosixPath('/usr/local/etc/liner-notes/empty')
        unrelated = PurePosixPath('/usr/local/etc/liner-notes-other/empty')
        old['directories'] = {str(old_dir): 'y', str(unrelated): 'y'}
        actual = package_directories(old, candidate)
        new_dir = PurePosixPath('/usr/local/share/liner-notes/help/ja')
        for expected in (old_dir, old_dir.parent, new_dir, new_dir.parent):
            self.assertIn(expected, actual)
        for unexpected in (unrelated, new_dir / 'wwiv.txt.sample', old_dir / 'unregistered'):
            self.assertNotIn(unexpected, actual)


@unittest.skipUnless(os.name == 'posix', 'POSIX modes and shell run on hosted Linux')
class FixturePermissions(unittest.TestCase):
    def setUp(self):
        self.assertEqual(os.geteuid(), 0, 'Hosted fixture ownership checks require sudo')
        self.mask = os.umask(0o077)
        self.temporary = tempfile.TemporaryDirectory(prefix='liner-public-dirs-')
        self.private = Path(self.temporary.name)
        self.jail = self.private / 'new-jail'
        (self.jail / 'usr/local/sbin').mkdir(parents=True)

    def tearDown(self):
        self.temporary.cleanup()
        os.umask(self.mask)

    def test_only_observed_public_directory_changes_and_repair_is_idempotent(self):
        secrets = [
            self.jail / 'etc/liner-notes/key',
            self.jail / 'var/db/liner-notes/data',
            self.jail / 'var/spool/liner-notes/pending',
            self.private / 'host-key',
        ]
        for secret in secrets:
            secret.parent.mkdir(parents=True, exist_ok=True)
            secret.write_bytes(b'private')
        before = {
            p: (stat.S_IMODE(p.lstat().st_mode), p.lstat().st_uid)
            for p in [self.private, self.jail, *self.jail.rglob('*')]
        }
        self.assertEqual(repair_legacy_sbin(self.jail), ['usr/local/sbin'])
        self.assertEqual(repair_legacy_sbin(self.jail), [])
        for path, metadata in before.items():
            expected = (0o755, 0) if path == self.jail / 'usr/local/sbin' else metadata
            self.assertEqual((stat.S_IMODE(path.lstat().st_mode), path.lstat().st_uid), expected)
        for secret in secrets:
            self.assertEqual(secret.read_bytes(), b'private')
            self.assertEqual(stat.S_IMODE(secret.stat().st_mode), 0o600)
        self.assertEqual(stat.S_IMODE(self.private.stat().st_mode), 0o700)

    def test_existing_public_modes_are_preserved(self):
        path = self.jail / 'usr/local/sbin'
        for mode in (0o555, 0o755):
            path.chmod(mode)
            self.assertEqual(repair_legacy_sbin(self.jail), [])
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), mode)

    def test_leaf_symlink_and_file_are_rejected_without_target_changes(self):
        path = self.jail / 'usr/local/sbin'
        path.rmdir()
        outside = self.private / 'outside'
        outside.mkdir()
        path.symlink_to(outside, target_is_directory=True)
        with self.assertRaises(ValueError):
            repair_legacy_sbin(self.jail)
        self.assertEqual(stat.S_IMODE(outside.stat().st_mode), 0o700)
        path.unlink()
        path.write_bytes(b'not a directory')
        with self.assertRaises(ValueError):
            repair_legacy_sbin(self.jail)
        self.assertEqual(path.read_bytes(), b'not a directory')

    def test_symlink_ancestor_and_relative_root_are_rejected(self):
        alias = self.private / 'alias'
        alias.symlink_to(self.jail, target_is_directory=True)
        with self.assertRaises(ValueError):
            repair_legacy_sbin(alias)
        with self.assertRaises(ValueError):
            repair_legacy_sbin(Path('relative-jail'))
        self.assertEqual(stat.S_IMODE((self.jail / 'usr/local/sbin').stat().st_mode), 0o700)

    def test_nonroot_owner_and_writable_ancestor_are_rejected(self):
        ancestor = self.jail / 'usr/local'
        os.chown(ancestor, 65534, 65534)
        with self.assertRaises(ValueError):
            repair_legacy_sbin(self.jail)
        os.chown(ancestor, 0, 0)
        ancestor.chmod(0o777)
        with self.assertRaises(ValueError):
            repair_legacy_sbin(self.jail)
        self.assertEqual(stat.S_IMODE((self.jail / 'usr/local/sbin').stat().st_mode), 0o700)

    def test_unexpected_modes_are_rejected(self):
        path = self.jail / 'usr/local/sbin'
        for mode in (0o750, 0o777, 0o4700):
            path.chmod(mode)
            with self.assertRaises(ValueError):
                repair_legacy_sbin(self.jail)
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), mode)

    def test_retained_operator_edit_and_verified_samples_are_preserved(self):
        root = self.private / 'share'
        helpdir = root / 'help' / 'ja'
        helpdir.mkdir(parents=True)
        edit = root / 'banner.txt'
        edit.write_bytes(b'operator banner')
        edits = {str(edit): (0, 0, 0o600, hashlib.sha256(edit.read_bytes()).hexdigest())}
        samples = {}
        for name in ['wwiv.txt', 'wwiv.txt.sample', 'settings.txt']:
            path = helpdir / name
            data = b'WWIV help' if name.startswith('wwiv.txt') else b'new settings'
            path.write_bytes(data)
            path.chmod(0o644)
            samples[str(path)] = (len(data), hashlib.sha256(data).hexdigest())
        directories = {root, helpdir.parent, helpdir}
        validate_retained_tree(root, edits, samples, directories)
        self.assertEqual(edit.read_bytes(), b'operator banner')
        self.assertEqual(stat.S_IMODE(edit.stat().st_mode), 0o600)
        for name in samples:
            self.assertTrue(Path(name).is_file())
        edit.chmod(0o644)
        with self.assertRaises(ValueError):
            validate_retained_tree(root, edits, samples, directories)
        edit.chmod(0o600)
        edit.write_bytes(b'changed banner!')
        with self.assertRaises(ValueError):
            validate_retained_tree(root, edits, samples, directories)
        edit.unlink()
        with self.assertRaises(ValueError):
            validate_retained_tree(root, edits, samples, directories)
        edit.mkdir()
        with self.assertRaises(ValueError):
            validate_retained_tree(root, edits, samples, directories | {edit})

    def test_retained_file_requires_exact_path_hash_size_mode_and_owner(self):
        root = self.private / 'etc'
        root.mkdir()
        item = root / 'web.toml'
        original = b'approved'
        signature = (len(original), hashlib.sha256(original).hexdigest())
        samples = {str(item): signature}
        for data in [b'not same', b'short']:
            with self.subTest(data=data):
                item.write_bytes(data)
                with self.assertRaises(ValueError):
                    validate_retained_tree(root, {}, samples, {root})
        item.write_bytes(original)
        for mode in [0o755, 0o664, 0o646, 0o4600, 0o2600]:
            with self.subTest(mode=mode):
                item.chmod(mode)
                with self.assertRaises(ValueError):
                    validate_retained_tree(root, {}, samples, {root})
        item.chmod(0o644)
        for uid, gid in [(65534, 0), (0, 65534)]:
            with self.subTest(uid=uid, gid=gid):
                os.chown(item, uid, gid)
                with self.assertRaises(ValueError):
                    validate_retained_tree(root, {}, samples, {root})
        os.chown(item, 0, 0)
        root.chmod(0o775)
        with self.assertRaises(ValueError):
            validate_retained_tree(root, {}, samples, {root})
        root.chmod(0o755)
        unknown = root / 'new-directory'
        unknown.mkdir()
        with self.assertRaises(ValueError):
            validate_retained_tree(root, {}, samples, {root})
        unknown.rmdir()
        alias = item.with_name(item.name + '.extra')
        item.rename(alias)
        with self.assertRaises(ValueError):
            validate_retained_tree(root, {}, samples, {root})
        self.assertEqual(alias.read_bytes(), original)

    def test_retained_links_and_fifo_never_open_the_target(self):
        from unittest.mock import patch

        root = self.private / 'share'
        root.mkdir()
        outside = self.private / 'outside'
        outside.write_bytes(b'fixture')
        item = root / 'approved'
        samples = {str(item): (7, hashlib.sha256(b'fixture').hexdigest())}
        for kind in ['symlink', 'directory-symlink', 'hardlink', 'fifo']:
            with self.subTest(kind=kind), ExitStack() as cleanup:
                if kind == 'symlink':
                    item.symlink_to(outside)
                elif kind == 'directory-symlink':
                    item.symlink_to(self.private, target_is_directory=True)
                elif kind == 'hardlink':
                    os.link(outside, item)
                else:
                    os.mkfifo(item)
                cleanup.callback(item.unlink)
                with patch.object(Path, 'open', side_effect=AssertionError('Opened unsafe entry')):
                    with self.assertRaises(ValueError):
                        validate_retained_tree(root, {}, samples, {root})
        self.assertEqual(outside.read_bytes(), b'fixture')

    def test_old_public_home_and_fresh_private_directory_checks(self):
        import pwd
        from unittest.mock import patch
        import freebsd_jail_state as state

        users = [pwd.getpwnam('daemon'), pwd.getpwnam('nobody')]
        self.assertNotEqual(users[0].pw_uid, users[1].pw_uid)
        self.private.chmod(0o755)
        paths = {}
        for user in users:
            home = self.private / user.pw_name
            home.mkdir(mode=0o700)
            os.chown(home, user.pw_uid, user.pw_gid)
            paths[str(home)] = user.pw_name
        public = self.private / users[0].pw_name
        public.chmod(0o755)

        def run(argv, *, user):
            subprocess.run(
                argv,
                user=user.pw_uid,
                group=user.pw_gid,
                extra_groups=[],
                check=True,
                capture_output=True,
            )

        with patch.dict(state.HOMES, paths, clear=True):
            with self.assertRaises(AssertionError):
                state.private_state(run, paths)  # fresh means inspect before any chmod
            self.assertEqual(stat.S_IMODE(public.stat().st_mode), 0o755)
            previous = state.private_state(run, paths, seed_operator=True)
            self.assertEqual(previous[str(public)], '0755')
            self.assertEqual(set(state.private_state(run, paths).values()), {'0700'})
            public.chmod(0o750)
            with self.assertRaises(AssertionError):
                state.private_state(run, paths, seed_operator=True)
            self.assertEqual(stat.S_IMODE(public.stat().st_mode), 0o750)
        alias = self.private / 'alias'
        alias.symlink_to(public, target_is_directory=True)
        with self.assertRaises(ValueError):
            state.directory_info(alias)
        with self.assertRaises(ValueError):
            state.directory_info(alias / 'nested')

    def test_package_child_uses_022_and_parent_keeps_private_mask(self):
        code = """
import json, pathlib, sys
pathlib.Path('public-dir').mkdir()
pathlib.Path('public-file').write_text('package payload')
print(json.dumps(sys.argv[1:]))
"""
        literal = ['name with spaces', '$(touch injected)', '; false', 'private\\name']
        result = subprocess.run(
            package_install_argv([sys.executable, '-c', code, *literal]),
            cwd=self.private,
            capture_output=True,
            text=True,
            timeout=15,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout), literal)
        self.assertFalse((self.private / 'injected').exists())
        self.assertEqual(stat.S_IMODE((self.private / 'public-dir').stat().st_mode), 0o755)
        self.assertEqual(stat.S_IMODE((self.private / 'public-file').stat().st_mode), 0o644)
        following = self.private / 'following-private-file'
        following.write_bytes(b'private')
        self.assertEqual(stat.S_IMODE(following.stat().st_mode), 0o600)
        previous = os.umask(0o077)
        self.assertEqual(previous, 0o077)


if __name__ == '__main__':
    unittest.main()
