import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'ci'))
from release_mode import profile_for


class ReleaseModeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.repo = Path(self.tmp.name)
        self.git('init', '-q')
        self.git('config', 'user.name', 'test')
        self.git('config', 'user.email', 'test@example.invalid')
        self.old = self.commit_version('0.77')

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.repo), *args], stderr=subprocess.PIPE).decode().strip()

    def commit_version(self, version):
        path = self.repo / 'docs/manual/manifest.json'
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps({'version': version}), encoding='utf-8')
        self.git('add', '-A')
        self.git('-c', 'commit.gpgsign=false', 'commit', '-qm', version)
        return self.git('rev-parse', 'HEAD')

    def test_numbered_change_selects_release(self):
        new = self.commit_version('0.78')
        self.assertEqual(profile_for(self.repo, 'push', {'before': self.old, 'after': new}, new), 'release')

    def test_ordinary_merge_selects_merge(self):
        (self.repo / 'readme').write_text('change', encoding='utf-8')
        self.git('add', '-A')
        self.git('-c', 'commit.gpgsign=false', 'commit', '-qm', 'change')
        new = self.git('rev-parse', 'HEAD')
        self.assertEqual(profile_for(self.repo, 'push', {'before': self.old, 'after': new}, new), 'merge')

    def test_missing_history_and_mismatched_head_fail_closed(self):
        for payload in ({'before': '0' * 40, 'after': self.old},
                        {'before': 'f' * 40, 'after': self.old},
                        {'before': self.old, 'after': 'f' * 40}):
            with self.subTest(payload=payload), self.assertRaises(ValueError):
                profile_for(self.repo, 'push', payload, self.old)

    def test_manual_profile_must_be_explicit(self):
        self.assertEqual(profile_for(self.repo, 'workflow_dispatch', {}, self.old, 'release'), 'release')
        with self.assertRaises(ValueError):
            profile_for(self.repo, 'workflow_dispatch', {}, self.old, 'unknown')

    def run_planner(self, before, after):
        event = self.repo / 'event.json'
        event.write_text(json.dumps({'before': before, 'after': after}), encoding='utf-8')
        output = self.repo / 'output.txt'
        env = dict(os.environ, GITHUB_EVENT_NAME='push', GITHUB_EVENT_PATH=str(event),
                   GITHUB_SHA=after, GITHUB_REF='refs/heads/main', GITHUB_OUTPUT=str(output))
        result = subprocess.run([sys.executable, str(ROOT / 'ci/release_mode.py')], cwd=self.repo,
                                env=env, capture_output=True, text=True)
        return result, output.read_text(encoding='utf8') if output.exists() else ''

    def test_planner_emits_merge_matrix_for_ordinary_commit(self):
        (self.repo / 'readme').write_text('change', encoding='utf-8')
        self.git('add', '-A')
        self.git('-c', 'commit.gpgsign=false', 'commit', '-qm', 'change')
        head = self.git('rev-parse', 'HEAD')
        result, output = self.run_planner(self.old, head)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('profile=merge', output)
        self.assertIn('matrix=', output)

    def test_numbered_release_fails_closed_until_fleet_is_complete(self):
        head = self.commit_version('0.78')
        result, output = self.run_planner(self.old, head)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Release fleet mismatch', result.stderr)
        self.assertNotIn('matrix=', output)

    def test_invalid_version_fails_closed(self):
        new = self.commit_version('not a version')
        with self.assertRaises(ValueError):
            profile_for(self.repo, 'push', {'before': self.old, 'after': new}, new)


if __name__ == '__main__':
    unittest.main()
