"""Check the pinned public RPM used for the Rocky policy upgrade, without a network request."""

import hashlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ci'))
import selinux_release_baseline as baseline


class BaselineTests(unittest.TestCase):
    def test_published_release_asset_identity(self):
        self.assertEqual(baseline.FILENAME, 'liner-notes-selinux-0.3.1-1.el10.noarch.rpm')
        self.assertEqual(
            baseline.URL,
            'https://github.com/matsuotakeshi/liner-notes/releases/download/'
            'v0.76.4/liner-notes-selinux-0.3.1-1.el10.noarch.rpm',
        )
        self.assertEqual(baseline.SIZE, 37359)
        self.assertEqual(
            baseline.SHA256, '596a869775196f65dd17e9c2506791e71db090e1a36b6e828d74aca40960a6e9'
        )

    def test_verified_download_is_rechecked_on_reuse(self):
        payload = b'fixture rpm'
        with (
            tempfile.TemporaryDirectory() as tmp,
            patch.object(baseline, 'SIZE', len(payload)),
            patch.object(baseline, 'SHA256', hashlib.sha256(payload).hexdigest()),
            patch.object(baseline, 'urlopen', return_value=io.BytesIO(payload)) as request,
        ):
            path = baseline.fetch(Path(tmp))
            self.assertEqual(path.name, baseline.FILENAME)
            self.assertEqual(path.read_bytes(), payload)
            self.assertEqual(baseline.fetch(Path(tmp)), path)
            path.write_bytes(b'corrupt rpm')
            with self.assertRaises(ValueError):
                baseline.fetch(Path(tmp))
            request.assert_called_once_with(baseline.URL, timeout=60)

    def test_invalid_download_is_never_published(self):
        expected = b'known RPM'
        for invalid in (expected[:-1], expected + b'x', b'?' * len(expected)):
            with (
                self.subTest(response=invalid),
                tempfile.TemporaryDirectory() as tmp,
                patch.object(baseline, 'SIZE', len(expected)),
                patch.object(baseline, 'SHA256', hashlib.sha256(expected).hexdigest()),
                patch.object(baseline, 'urlopen', return_value=io.BytesIO(invalid)),
            ):
                with self.assertRaisesRegex(ValueError, 'size or SHA-256 mismatch'):
                    baseline.fetch(Path(tmp))
                self.assertEqual(list(Path(tmp).iterdir()), [])


if __name__ == '__main__':
    unittest.main()
