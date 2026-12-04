"""Optional native-CI adapter for the separately installed VM coordinator.

The coordinator is enabled explicitly through runner configuration. If enabled,
missing or unsafe client files and coordinator failures fail the CI target.
"""
import importlib.util
import os
from pathlib import Path
import stat

CLIENT=Path('/usr/local/lib/ci-vm-platform/ci_entry.py')
SOCKET='/run/ci-vm-platform/lease.sock'


def _coordinator():
    # The trusted client and every parent directory must be root-owned and
    # unwritable by group/other users. Refuse symlinks at every level.
    for path in [CLIENT,*CLIENT.parents]:
        info=path.lstat()
        if stat.S_ISLNK(info.st_mode) or info.st_uid!=0 or info.st_mode & 0o022:
            raise RuntimeError('unsafe CI VM client path')
    spec=importlib.util.spec_from_file_location('ci_vm_shared_client',CLIENT)
    if spec is None or spec.loader is None: raise RuntimeError('CI VM client unavailable')
    module=importlib.util.module_from_spec(spec); spec.loader.exec_module(module)
    return module.Coordinator(SOCKET)


def run_target(target,cancelled,operation):
    # Both native CI implementations retain `debian` as a debian13 alias.
    target='debian13' if target=='debian' else target
    targets={x.strip() for x in os.environ.get('CI_VM_TARGETS','').split(',') if x.strip()}
    if targets-{'freebsd','rocky','debian12','debian13','ubuntu','solaris'}:
        raise RuntimeError('invalid CI VM target configuration')
    if target not in targets: return operation()
    if cancelled.is_set(): raise RuntimeError('CI cancelled before VM request')
    client=_coordinator(); lease=None; finalized=False
    try:
        reply=client.acquire(target,cancelled.is_set)
        lease=reply.get('lease')
        if not isinstance(lease,str) or not lease or reply.get('ssh_ready') is not True:
            raise RuntimeError('VM lease or SSH readiness missing')
        if cancelled.is_set(): raise RuntimeError('CI cancelled before target work')
        result=operation()
        op='release' if result.get('status')=='passed' and not cancelled.is_set() else 'hold'
        client.call({'op':op,'lease':lease}); finalized=True
        return result
    finally:
        if lease is not None and not finalized:
            try: client.call({'op':'hold','lease':lease})
            except Exception: pass  # disconnect is also held by the service
        client.close()
