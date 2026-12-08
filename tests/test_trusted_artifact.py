import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'ci'))
from trusted_artifact import read_verified_receipt, verified_metadata


class TrustedArtifactTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.archive = Path(self.tmp.name) / 'artifact.zip'
        with zipfile.ZipFile(self.archive, 'w') as bundle:
            bundle.writestr('PROVENANCE.json', json.dumps({'schema': 1, 'source_sha': 'a' * 40}))
        digest = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        self.run = {'id': 42, 'run_attempt': 1, 'workflow_id': 7, 'repository': {'id': 5},
                    'head_repository': {'id': 5}, 'head_sha': 'a' * 40, 'head_branch': 'main',
                    'event': 'push', 'status': 'completed', 'conclusion': 'success'}
        self.artifact = {'id': 70, 'name': 'candidate', 'expired': False, 'digest': 'sha256:' + digest,
                         'workflow_run': {'id': 42, 'repository_id': 5, 'head_repository_id': 5,
                                          'head_sha': 'a' * 40, 'head_branch': 'main'}}

    def test_verified_metadata_and_receipt(self):
        run, artifact = verified_metadata(self.run, self.artifact, 5, 7, 'candidate')
        self.assertEqual(run['id'], 42)
        self.assertEqual(read_verified_receipt(self.archive, artifact['sha256'])['schema'], 1)

    def test_foreign_run_and_artifact_are_rejected(self):
        for name, key, value in [('run', 'workflow_id', 8), ('run', 'head_branch', 'feature'),
                                 ('run', 'event', 'pull_request'), ('run', 'conclusion', 'failure'),
                                 ('artifact', 'expired', True), ('artifact', 'name', 'other'),
                                 ('artifact', 'digest', None)]:
            with self.subTest(name=name, key=key):
                item = getattr(self, name)
                old = item[key]
                item[key] = value
                with self.assertRaises(ValueError):
                    verified_metadata(self.run, self.artifact, 5, 7, 'candidate')
                item[key] = old
        self.artifact['workflow_run']['id'] = 43
        with self.assertRaises(ValueError):
            verified_metadata(self.run, self.artifact, 5, 7, 'candidate')

    def test_tampered_archive_and_duplicate_receipt_rejected(self):
        expected = self.artifact['digest'].removeprefix('sha256:')
        self.archive.write_bytes(b'altered')
        with self.assertRaisesRegex(ValueError, 'digest mismatch'):
            read_verified_receipt(self.archive, expected)
        with zipfile.ZipFile(self.archive, 'w') as bundle:
            bundle.writestr('PROVENANCE.json', '{}')
            with self.assertWarns(UserWarning):
                bundle.writestr('PROVENANCE.json', '{}')
        expected = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            read_verified_receipt(self.archive, expected)

    def test_oversized_receipt_rejected(self):
        with zipfile.ZipFile(self.archive, 'w') as bundle:
            bundle.writestr('PROVENANCE.json', ' ' * 65537)
        expected = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        with self.assertRaisesRegex(ValueError, 'Unsafe'):
            read_verified_receipt(self.archive, expected)


if __name__ == '__main__':
    unittest.main()
