"""Import the actual jail entry point with -I, without executing jail operations.

Hosted CI supplies /ci/source as a link to this checkout. No mock modules or
PYTHONPATH entries may make a missing dependency appear to pass this test.
"""

import json
import os
import runpy
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class IsolatedImport(unittest.TestCase):
    def test_rollback_requires_one_pinned_downgrade(self):
        check = runpy.run_path('/ci/source/ci/freebsd_upgrade_jail.py')['check_downgrade_plan']
        # Same-version candidates gain a pkg revision in the upgrade fixture.
        installed, previous = '0.77_1', '0.77'
        plan = (
            'The following 1 package(s) will be affected (of 0 checked):\n'
            '\tliner-notes: 0.77_1 -> 0.77\n'
            'Number of packages to be downgraded: 1\n'
        )
        for code in (0, 1):
            check(subprocess.CompletedProcess([], code, plan), installed, previous)
        for code, output in (
            (2, plan),
            (1, ''),
            (1, plan.replace('1 package(s)', '2 package(s)')),
            (1, plan.replace('-> 0.77', '-> 0.770')),
            (1, plan.replace('0.77_1', '0.77')),
        ):
            with self.subTest(code=code, output=output), self.assertRaises(ValueError):
                check(subprocess.CompletedProcess([], code, output), installed, previous)

    def test_real_entrypoint_imports_in_isolated_python(self):
        self.assertEqual(
            Path('/ci/source').resolve(),
            ROOT,
            'Hosted fixture must map /ci/source to this checkout',
        )
        code = """
import json, pathlib, runpy, sys
assert sys.flags.isolated == 1
assert '/ci/source/ci' not in sys.path
entry = runpy.run_path('/ci/source/ci/freebsd_upgrade_jail.py', run_name='import_check')
helper = sys.modules['freebsd_upgrade_root']
assert pathlib.Path(helper.__file__).resolve() == pathlib.Path('/ci/source/ci/freebsd_upgrade_root.py').resolve()
assert entry['write_door_fixture'] is helper.write_door_fixture
assert entry['PHASE'] == 'admission' and callable(entry['main'])
assert '/ci/source/ci' in sys.path
print(json.dumps({'isolated': True, 'entrypoint_imported': True, 'main_executed': False}))
"""
        with tempfile.TemporaryDirectory() as temporary:
            # Neither a current-directory nor PYTHONPATH module may supply the
            # dependency. -I must import only the explicitly trusted source.
            Path(temporary, 'freebsd_upgrade_root.py').write_text(
                "raise RuntimeError('Untrusted import path used')\n", encoding='utf8'
            )
            environment = dict(os.environ, PYTHONPATH=temporary)
            result = subprocess.run(
                [sys.executable, '-I', '-c', code],
                cwd=temporary,
                env=environment,
                capture_output=True,
                text=True,
                timeout=30,
            )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(
            json.loads(result.stdout),
            {'isolated': True, 'entrypoint_imported': True, 'main_executed': False},
        )


if __name__ == '__main__':
    unittest.main()
