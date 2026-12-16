"""Negative cases for the read-only package display inventory."""

from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ci'))
from check_display_payload import check_payload


class DisplayPayload(unittest.TestCase):
    def test_exact_payload_and_removal(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            reference = root / 'standard'
            installed = root / 'display'
            path = Path('ui/mmm/ja/menus/main.txt')
            for folder in (reference, installed):
                (folder / path).parent.mkdir(parents=True)
                (folder / path).write_bytes('掲示板'.encode())
            check_payload(installed, standard=reference)
            with self.assertRaises(ValueError):
                check_payload(installed, removed=True)
            extra = installed / 'stale.txt'
            extra.write_bytes(b'old')
            with self.assertRaisesRegex(ValueError, 'stale.txt'):
                check_payload(installed, standard=reference)
            extra.unlink()
            (installed / path).write_bytes(b'changed')
            with self.assertRaisesRegex(ValueError, 'main.txt'):
                check_payload(installed, standard=reference)
            (installed / path).unlink()
            with self.assertRaisesRegex(ValueError, 'main.txt'):
                check_payload(installed, standard=reference)
            check_payload(installed, removed=True)
            stale = installed / 'main.txt.old'
            stale.write_bytes(b'previous menu')
            with self.assertRaisesRegex(ValueError, 'retained'):
                check_payload(installed, removed=True)
            (installed / path).write_bytes((reference / path).read_bytes())
            with self.assertRaisesRegex(ValueError, 'main.txt.old'):
                check_payload(installed, standard=reference)
            stale.unlink()
            (installed / path).unlink()
            if sys.platform != 'win32':
                (installed / path).symlink_to(reference / path)
                with self.assertRaisesRegex(ValueError, 'Unexpected display entry'):
                    check_payload(installed, standard=reference)


if __name__ == '__main__':
    unittest.main()
