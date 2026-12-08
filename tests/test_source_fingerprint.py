from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'ci'))
from source_fingerprint import source_fingerprint


class FingerprintTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.repo = Path(self.tmp.name)
        self.git('init', '-q')
        self.git('config', 'user.name', 'test')
        self.git('config', 'user.email', 'test@example.invalid')
        self.git('config', 'core.autocrlf', 'false')
        (self.repo / 'input').write_bytes(b'hello\x00world')
        self.first = self.commit('first')

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.repo), *args], stderr=subprocess.PIPE).decode().strip()

    def commit(self, message):
        self.git('add', '-A')
        self.git('-c', 'commit.gpgsign=false', 'commit', '--allow-empty', '-qm', message)
        return self.git('rev-parse', 'HEAD')

    def test_same_tree_different_commit_has_same_fingerprint(self):
        later = self.commit('no source change')
        self.assertNotEqual(self.first, later)
        self.assertEqual(source_fingerprint(self.repo, self.first), source_fingerprint(self.repo, later))

    def test_changed_blob_and_path_are_distinct(self):
        original = source_fingerprint(self.repo, self.first)
        (self.repo / 'input').write_bytes(b'hello\x00changed')
        changed = self.commit('changed')
        self.assertNotEqual(original, source_fingerprint(self.repo, changed))
        self.git('mv', 'input', 'new name')
        renamed = self.commit('renamed')
        self.assertNotEqual(source_fingerprint(self.repo, changed), source_fingerprint(self.repo, renamed))

    def test_mode_change_invalidates_fingerprint(self):
        blob = self.git('rev-parse', 'HEAD:input')
        self.git('update-index', '--cacheinfo', f'100755,{blob},input')
        self.git('-c', 'commit.gpgsign=false', 'commit', '-qm', 'mode')
        self.assertNotEqual(source_fingerprint(self.repo, self.first),
                            source_fingerprint(self.repo, self.git('rev-parse', 'HEAD')))

    def test_missing_and_malformed_commits_fail(self):
        for value in ('main', '0' * 40, 'F' * 40, 'f' * 40):
            with self.subTest(value=value), self.assertRaises(ValueError):
                source_fingerprint(self.repo, value)


if __name__ == '__main__':
    unittest.main()
