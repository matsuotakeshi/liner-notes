import hashlib
import json
import zipfile
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'ci'))
from reuse_checks import verify_api_candidate, verify_reuse
from source_fingerprint import source_fingerprint


class ReuseTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.repo = Path(self.tmp.name)
        self.git('init', '-q')
        self.git('config', 'user.name', 'test')
        self.git('config', 'user.email', 'test@example.invalid')
        (self.repo / 'input').write_text('source', encoding='utf8')
        self.old = self.commit('source')
        self.new = self.commit('same tree')
        self.archive = self.repo / 'candidate.zip'
        self.archive.write_bytes(b'artifact bytes')
        self.env = 'b' * 64
        self.record = dict(schema=1, platform='rocky', source_sha=self.old, run_id=42, run_attempt=1,
                           test_status='passed', commit_agnostic=True, input_schema='full-git-tree-v1',
                           source_sha256=source_fingerprint(self.repo, self.old), environment_sha256=self.env,
                           artifact_name='candidate')
        self.run = dict(id=42, run_attempt=1, head_sha=self.old, head_branch='main', event='push',
                        conclusion='success', workflow='native.yml')
        self.artifact = dict(run_id=42, name='candidate', sha256=hashlib.sha256(b'artifact bytes').hexdigest())

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.repo), *args], stderr=subprocess.PIPE).decode().strip()

    def commit(self, message):
        self.git('add', '-A')
        self.git('-c', 'commit.gpgsign=false', 'commit', '--allow-empty', '-qm', message)
        return self.git('rev-parse', 'HEAD')

    def check(self, profile='merge', evaluated=None):
        return verify_reuse(self.repo, evaluated or self.new, 'rocky', profile, self.record,
                            self.run, self.artifact, self.archive, self.env, 'native.yml')

    def test_merge_preserves_both_revisions(self):
        result = self.check()
        self.assertEqual((result['source_sha'], result['evaluation_sha'], result['disposition']),
                         (self.old, self.new, 'reused'))

    def test_release_rejects_mixed_revisions(self):
        with self.assertRaisesRegex(ValueError, 'exact source'):
            self.check('release')
        self.assertEqual(self.check('release', self.old)['disposition'], 'same-commit')

    def test_wrong_run_artifact_environment_and_missing_attestation_fail(self):
        cases = [('run', 'head_branch', 'feature'), ('run', 'conclusion', 'failure'),
                 ('artifact', 'run_id', 43), ('artifact', 'sha256', 'c' * 64),
                 ('record', 'environment_sha256', 'c' * 64), ('record', 'commit_agnostic', False),
                 ('record', 'test_status', 'skipped')]
        for name, key, value in cases:
            with self.subTest(name=name, key=key):
                item = getattr(self, name)
                old = item[key]
                item[key] = value
                with self.assertRaises(ValueError):
                    self.check()
                item[key] = old

    def test_changed_tree_and_nonancestor_fail(self):
        (self.repo / 'input').write_text('different', encoding='utf8')
        changed = self.commit('changed')
        with self.assertRaisesRegex(ValueError, 'inputs changed'):
            self.check(evaluated=changed)
        self.record['source_sha'] = changed
        self.run['head_sha'] = changed
        with self.assertRaisesRegex(ValueError, 'not an ancestor'):
            self.check(evaluated=self.old)

    def test_end_to_end_api_provenance_preserves_original_commit(self):
        with zipfile.ZipFile(self.archive, 'w') as bundle:
            bundle.writestr('PROVENANCE.json', json.dumps(self.record))
        digest = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        raw_run = dict(self.run, workflow_id=7, repository={'id': 5},
                       head_repository={'id': 5}, status='completed')
        raw_artifact = {'id': 70, 'name': 'candidate', 'expired': False, 'digest': 'sha256:' + digest,
                        'workflow_run': {'id': 42, 'repository_id': 5, 'head_repository_id': 5,
                                         'head_sha': self.old, 'head_branch': 'main'}}
        result = verify_api_candidate(self.repo, self.new, 'rocky', 'merge', raw_run,
                                      raw_artifact, self.archive, self.env, 5, 7, 'candidate')
        self.assertEqual((result['source_sha'], result['evaluation_sha']), (self.old, self.new))
        raw_artifact['workflow_run']['head_sha'] = self.new
        with self.assertRaises(ValueError):
            verify_api_candidate(self.repo, self.new, 'rocky', 'merge', raw_run,
                                 raw_artifact, self.archive, self.env, 5, 7, 'candidate')

    def test_tampered_archive_fails(self):
        self.archive.write_bytes(b'tampered')
        with self.assertRaisesRegex(ValueError, 'digest mismatch'):
            self.check()


if __name__ == '__main__':
    unittest.main()
