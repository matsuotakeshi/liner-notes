import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'ci'))
from candidate_index import assemble_index
from source_fingerprint import source_fingerprint


class CandidateIndexTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.repo = Path(self.tmp.name)
        self.git('init', '-q')
        self.git('config', 'user.name', 'test')
        self.git('config', 'user.email', 'test@example.invalid')
        (self.repo / 'input').write_text('source', encoding='utf8')
        self.first = self.commit('first')
        self.second = self.commit('same tree')
        self.current = self.commit('same tree again')
        self.env = 'b' * 64
        self.entries = {p: self.candidate(p, sha, ident) for p, sha, ident in
                        [('freebsd15', self.first, 41), ('rocky10', self.second, 42)]}

    def git(self, *args):
        return subprocess.check_output(['git', '-C', str(self.repo), *args], stderr=subprocess.PIPE).decode().strip()

    def commit(self, message):
        self.git('add', '-A')
        self.git('-c', 'commit.gpgsign=false', 'commit', '--allow-empty', '-qm', message)
        return self.git('rev-parse', 'HEAD')

    def candidate(self, platform, sha, ident):
        name = platform + '-candidate'
        record = dict(schema=1, platform=platform, source_sha=sha, run_id=ident, run_attempt=1,
                      test_status='passed', commit_agnostic=True, input_schema='full-git-tree-v1',
                      source_sha256=source_fingerprint(self.repo, sha), environment_sha256=self.env,
                      artifact_name=name)
        archive = self.repo / (platform + '.zip')
        with zipfile.ZipFile(archive, 'w') as bundle:
            bundle.writestr('PROVENANCE.json', json.dumps(record))
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        run = dict(id=ident, run_attempt=1, workflow_id=7, repository={'id': 5},
                   head_repository={'id': 5}, head_sha=sha, head_branch='main',
                   event='push', status='completed', conclusion='success')
        artifact = dict(id=ident + 100, name=name, expired=False, digest='sha256:' + digest,
                        workflow_run=dict(id=ident, repository_id=5, head_repository_id=5,
                                          head_sha=sha, head_branch='main'))
        return {'run': run, 'artifact': artifact, 'archive': archive}

    def index(self, profile='merge'):
        return assemble_index(self.repo, self.current, profile, self.entries,
                              ['freebsd15', 'rocky10'], {'freebsd15': self.env, 'rocky10': self.env},
                              5, {'freebsd15': 7, 'rocky10': 7},
                              {'freebsd15': 'freebsd15-candidate', 'rocky10': 'rocky10-candidate'})

    def test_merge_index_preserves_per_platform_source_sha(self):
        index = self.index()
        self.assertEqual(index['kind'], 'provenance-only')
        self.assertEqual(index['evaluation_sha'], self.current)
        self.assertEqual(index['platforms']['freebsd15']['source_sha'], self.first)
        self.assertEqual(index['platforms']['rocky10']['source_sha'], self.second)
        self.assertTrue(all(row['disposition'] == 'reused' for row in index['platforms'].values()))

    def test_release_cannot_mix_revisions(self):
        with self.assertRaisesRegex(ValueError, 'exact source'):
            self.index('release')

    def test_missing_and_tampered_candidates_reject_entire_index(self):
        old = self.entries.pop('rocky10')
        with self.assertRaisesRegex(ValueError, 'Missing'):
            self.index()
        self.entries['rocky10'] = old
        old['archive'].write_bytes(b'altered')
        with self.assertRaisesRegex(ValueError, 'digest mismatch'):
            self.index()


if __name__ == '__main__':
    unittest.main()
