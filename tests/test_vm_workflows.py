import unittest
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import yaml


ROOT=Path(__file__).resolve().parents[1]


class WorkflowLeaseTests(unittest.TestCase):
    def test_direct_freebsd_connections_are_wrapped(self):
        seen=set()
        for path in (ROOT/'.github/workflows').glob('*.yml'):
            doc=yaml.safe_load(path.read_text(encoding='utf8')) or {}
            for job in (doc.get('jobs') or {}).values():
                for step in job.get('steps',[]):
                    script=step.get('run','')
                    if '10.0.0.50' in script or 'id_ed25519_freebsd_ci' in script:
                        seen.add(path.name)
                        self.assertIn('/usr/local/bin/ci-vm-run --target freebsd',script,path.name)
        self.assertEqual(seen,{'freebsd-package.yml','freebsd-source-test.yml',
                               'freebsd-ssh-test.yml','freebsd-upgrade-acceptance.yml'})

    @unittest.skipUnless(shutil.which('bash'), 'bash required')
    def test_shell_wrapper_runs_body_once(self):
        doc=yaml.safe_load((ROOT/'.github/workflows/freebsd-package.yml').read_text(encoding='utf8'))
        steps=doc['jobs']['package']['steps']
        script=next(step['run'] for step in steps if step.get('name')=='Build and inspect pkg on FreeBSD CI host')
        guard=script.split('          src=',1)[0] if '          src=' in script else script.split('src=',1)[0]
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp); count=root/'count'; runner=root/'runner'; script_file=root/'step.sh'
            runner.write_text('#!/bin/sh\necho call >> "$COUNT_FILE"\nshift 3\nexec "$@"\n')
            runner.chmod(0o755)
            script_file.write_text(guard.replace('/usr/local/bin/ci-vm-run',str(runner))+'echo BODY\n')
            env=dict(os.environ,CI_VM_TARGETS='freebsd',COUNT_FILE=str(count))
            env.pop('CI_VM_LEASE_ACTIVE',None)
            result=subprocess.run(['bash',str(script_file)],env=env,text=True,capture_output=True,timeout=10)
            self.assertEqual(result.returncode,0,result.stderr)
            self.assertEqual(result.stdout.strip(),'BODY')
            self.assertEqual(count.read_text().splitlines(),['call'])


if __name__=='__main__': unittest.main()
