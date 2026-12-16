"""Ensure the hosted release job never attests a failed RPM transaction."""

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ci'))
import selinux_release_upgrade as upgrade
from selinux_rpm_root import RpmScriptletError


class UpgradeTests(unittest.TestCase):
    def test_failed_scriptlet_in_any_phase_prevents_receipt(self):
        sha = 'a' * 40
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            old, candidate = root / 'previous.rpm', root / 'candidate.rpm'
            old.write_bytes(b'old')
            candidate.write_bytes(b'new')
            original = dict(
                source_sha=sha,
                rpm_filename=candidate.name,
                policy_version='0.3.1-2.el10',
                rpm_sha256=hashlib.sha256(b'new').hexdigest(),
                policy_sha256='b' * 64,
            )
            (root / 'SELINUX-ACCEPTANCE.json').write_text(json.dumps(original))
            for failed_operation in ('-i', '-U', '-e'):
                for returncode, diagnostic, error in [
                    (
                        0,
                        'warning: %postun(policy) scriptlet failed, exit status 1',
                        RpmScriptletError,
                    ),
                    (1, 'transaction failed', subprocess.CalledProcessError),
                ]:

                    def run(argv, **options):
                        if argv[:2] == ['rpm', '-q']:
                            return subprocess.CompletedProcess(argv, 1)
                        if argv[0] == '/usr/bin/rpm':
                            self.assertEqual(options['env']['LC_ALL'], 'C')
                            if argv[1] == failed_operation:
                                return subprocess.CompletedProcess(argv, returncode, '', diagnostic)
                        return subprocess.CompletedProcess(argv, 0, '', '')

                    with (
                        self.subTest(operation=failed_operation, status=returncode),
                        patch.dict(
                            os.environ,
                            {
                                'CI_SELINUX_DISPOSABLE': '1',
                                'SOURCE_SHA': sha,
                                'LC_ALL': 'ja_JP.UTF-8',
                            },
                        ),
                        patch.object(
                            upgrade.platform,
                            'freedesktop_os_release',
                            return_value={'ID': 'rocky', 'VERSION_ID': '10.3'},
                        ),
                        patch.object(Path, 'is_file', return_value=True),
                        patch.object(
                            upgrade,
                            'output',
                            side_effect=['0.3.1-1.el10', upgrade.NAME, 'local', 'local'],
                        ),
                        patch.object(
                            upgrade,
                            'check_installed',
                            side_effect=['c' * 64, original['policy_sha256']],
                        ),
                        patch.object(subprocess, 'run', side_effect=run),
                        self.assertRaises(error),
                    ):
                        upgrade.main(old, root)
                    self.assertFalse((root / 'SELINUX-UPGRADE.json').exists())


if __name__ == '__main__':
    unittest.main()
