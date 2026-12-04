import os
from pathlib import Path
import sys
import threading
import unittest
from unittest import mock

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'ci'))
import vm_lease


class Client:
    def __init__(self): self.calls=[]
    def acquire(self,target,cancelled): self.calls.append(('acquire',target)); return {'lease':'x','ssh_ready':True}
    def call(self,request): self.calls.append((request['op'],request['lease'])); return {'ok':True}
    def close(self): self.calls.append(('close',))


class LeaseTests(unittest.TestCase):
    def test_unconfigured_target_preserves_existing_execution(self):
        with mock.patch.dict(os.environ,{'CI_VM_TARGETS':''}):
            self.assertEqual(vm_lease.run_target('freebsd',threading.Event(),lambda:{'status':'passed'}),{'status':'passed'})

    def test_only_finished_target_releases_lease(self):
        client=Client()
        with mock.patch.dict(os.environ,{'CI_VM_TARGETS':'freebsd'}), mock.patch.object(vm_lease,'_coordinator',return_value=client):
            vm_lease.run_target('freebsd',threading.Event(),lambda:{'status':'passed'})
        self.assertEqual(client.calls,[('acquire','freebsd'),('release','x'),('close',)])

    def test_failed_target_holds_vm(self):
        client=Client()
        with mock.patch.dict(os.environ,{'CI_VM_TARGETS':'freebsd'}), mock.patch.object(vm_lease,'_coordinator',return_value=client):
            vm_lease.run_target('freebsd',threading.Event(),lambda:{'status':'failed'})
        self.assertEqual(client.calls,[('acquire','freebsd'),('hold','x'),('close',)])

    def test_debian_alias_shares_same_lease(self):
        client=Client()
        with mock.patch.dict(os.environ,{'CI_VM_TARGETS':'debian13'}), mock.patch.object(vm_lease,'_coordinator',return_value=client):
            vm_lease.run_target('debian',threading.Event(),lambda:{'status':'passed'})
        self.assertEqual(client.calls[0],('acquire','debian13'))

    def test_bad_target_configuration_rejected(self):
        with mock.patch.dict(os.environ,{'CI_VM_TARGETS':'freebsdd'}), self.assertRaises(RuntimeError):
            vm_lease.run_target('freebsd',threading.Event(),lambda:{'status':'passed'})


if __name__=='__main__':
    unittest.main()
