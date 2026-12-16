#!/usr/bin/python3 -I
"""Build and accept the distributable SELinux RPM on the designated Rocky 10.2 guest."""

import argparse
import base64
from contextlib import contextmanager
import ctypes
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
from typing import NamedTuple

ACQUISITION = Path('/usr/local/libexec/liner-notes-ci/selinux_root.py')
NAME = 'liner-notes-selinux'
BASE_EVR = '42.1.18-4.el10_2.4.noarch'
PP = Path('/usr/share/selinux/packages/liner_notes.pp')
LABEL_TOOL = Path('/usr/sbin/liner-notes-selinux')
LICENSE_DIR = Path('/usr/share/licenses') / NAME
# Both scriptlet generations may restore the labels of these installed entrypoints.
ENTRYPOINTS = (
    Path('/usr/sbin/liner-notes'),
    Path('/usr/sbin/liner-notes-web'),
    *(
        Path('/usr/bin') / ('liner-notes-' + s)
        for s in ('link', 'admin', 'memberctl', 'vaultctl', 'dbconvert', 'zmodem')
    ),
    *(Path('/usr/libexec/liner-notes') / s for s in ('door-broker', 'door-isolation')),
)
PAYLOAD_PATHS = {PP, LABEL_TOOL, LICENSE_DIR, LICENSE_DIR / 'LICENSE'}
LIMIT = 2 * 1024 * 1024
RPM = '/usr/bin/rpm'
MODULE = '/usr/sbin/semodule'
NEVRA = '%{NAME}-%{VERSION}-%{RELEASE}.%{ARCH}'
DOMAIN = re.compile(r':liner_notes(?:_[a-z0-9_]+)?_t:')


class RpmScriptletError(RuntimeError):
    """RPM reported a non-fatal scriptlet failure."""


def run_policy_rpm(environment, *args):
    # RPM 4 can return zero after %post or %postun fails. Its scriptlet
    # diagnostics use the caller's locale; check both output streams in C.
    result = subprocess.run(
        [RPM, *args],
        capture_output=True,
        encoding='utf-8',
        errors='replace',
        timeout=300,
        env={**environment, 'LC_ALL': 'C'},
    )
    result.check_returncode()
    if re.search(
        r'\bscriptlet failed\b|\bfailed to exec(?:ute)? scriptlet\b',
        result.stderr + '\n' + result.stdout,
        re.IGNORECASE,
    ):
        raise RpmScriptletError('RPM reported a failed scriptlet during ' + args[0])


def acquisition():
    for path in [ACQUISITION, *ACQUISITION.parents]:
        info = path.lstat()
        expected = stat.S_ISREG if path == ACQUISITION else stat.S_ISDIR
        if not expected(info.st_mode) or info.st_uid != 0 or info.st_mode & 0o022:
            raise ValueError('Unsafe installed source-acquisition library')
    spec = importlib.util.spec_from_file_location('liner_ci_acquisition', ACQUISITION)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def policy_modules(api):
    return [
        line.split()
        for line in api.installed_modules().splitlines()
        if len(line.split()) >= 2 and line.split()[1] == 'liner_notes'
    ]


def installed(api):
    # Unlike rpm -q, a query error cannot be mistaken for an absent package.
    names = api.command(RPM, '-qa', '--qf', NEVRA + '\n').stdout.splitlines()
    if not names:
        raise ValueError('Cannot inventory the Rocky package database')
    return {n for n in names if n.startswith(NAME + '-')}


def clean_target(api):
    if installed(api) or policy_modules(api) or any(os.path.lexists(p) for p in PAYLOAD_PATHS):
        raise ValueError('Pre-existing package, module or policy tool on the designated guest')
    if DOMAIN.search(api.command('/usr/bin/ps', '-eZ').stdout):
        raise ValueError('Pre-existing confined Liner Notes process')


class Entrypoint(NamedTuple):
    device: int
    inode: int
    mode: int
    uid: int
    gid: int
    mtime_ns: int
    size: int
    label: bytes
    digest: str


def fingerprint(path):
    """Contents and metadata of a root-owned, non-writable packaged entrypoint."""
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_uid != 0 or info.st_mode & 0o6022:
        raise ValueError('Unsafe canonical Liner Notes entrypoint: ' + str(path))
    return Entrypoint(
        info.st_dev,
        info.st_ino,
        info.st_mode,
        info.st_uid,
        info.st_gid,
        info.st_mtime_ns,
        info.st_size,
        os.getxattr(path, 'security.selinux'),
        sha256(path),
    )


def original_entrypoints(api):
    existing = {}
    for path in ENTRYPOINTS:
        if not os.path.lexists(path):
            continue
        owners = api.command(RPM, '-qf', '--qf', '%{NAME}\n', path).stdout.splitlines()
        if len(owners) != 1 or owners[0] not in {
            'liner-notes',
            'liner-notes-web',
            'liner-notes-link',
        }:
            raise ValueError('Unknown owner of canonical entrypoint: ' + str(path))
        existing[path] = fingerprint(path)
    return existing


@contextmanager
def protected_entrypoints(api, work):
    """Only private copies receive RPM restorecon; return to the original mount namespace."""
    originals = original_entrypoints(api)
    original_ns = os.open('/proc/self/ns/mnt', os.O_RDONLY | os.O_CLOEXEC)
    new_namespace = False
    libc = ctypes.CDLL(None, use_errno=True)
    clone_newns = 0x00020000
    copies = work / 'entrypoint-masks'
    try:
        if libc.unshare(clone_newns) != 0:
            raise OSError(ctypes.get_errno(), 'Cannot isolate the RPM scriptlet mount namespace')
        new_namespace = True
        api.command('/usr/bin/mount', '--make-rprivate', '/')
        copies.mkdir(mode=0o700)
        for index, (path, before) in enumerate(originals.items()):
            if fingerprint(path) != before:
                raise ValueError('Canonical entrypoint changed before masking')
            copy = copies / str(index)
            shutil.copyfile(path, copy)
            os.chown(copy, before.uid, before.gid)
            copy.chmod(stat.S_IMODE(before.mode))
            os.setxattr(copy, 'security.selinux', before.label)
            if sha256(copy) != before.digest:
                raise ValueError('Private entrypoint copy differs')
            api.command('/usr/bin/mount', '--bind', copy, path)
            masked = path.stat()
            if not path.samefile(copy) or (masked.st_dev, masked.st_ino) == (
                before.device,
                before.inode,
            ):
                raise ValueError('Private entrypoint mount was not established')
        yield
    finally:
        try:
            if new_namespace:
                if libc.setns(original_ns, clone_newns) != 0:
                    raise OSError(ctypes.get_errno(), 'Cannot return to original mount namespace')
                if original_entrypoints(api) != originals:
                    raise RuntimeError('Original package entrypoints changed during acceptance')
                if copies.exists():
                    shutil.rmtree(copies)
        finally:
            os.close(original_ns)


def baseline(api):
    os_release = dict(
        line.split('=', 1)
        for line in Path('/etc/os-release').read_text().splitlines()
        if '=' in line
    )
    if (
        os_release.get('ID', '').strip('"') != 'rocky'
        or os_release.get('VERSION_ID', '').strip('"') != '10.2'
        or '10.0.0.51' not in api.command('/usr/bin/hostname', '-I').stdout.split()
    ):
        raise ValueError('Designated Rocky 10.2 build guest required')
    for role in ('targeted', 'devel'):
        package = 'selinux-policy-' + role
        if api.command(RPM, '-q', '--qf', NEVRA, package).stdout != package + '-' + BASE_EVR:
            raise ValueError('Baseline package version mismatch: ' + package)
    if api.command('/usr/sbin/getenforce').stdout.strip() != 'Enforcing':
        raise ValueError('Rocky must already be Enforcing')


def build(api, source, work):
    policy = source / 'linux/selinux'
    top = work / 'rpmbuild'
    for sub in ('BUILD', 'BUILDROOT', 'RPMS', 'SOURCES', 'SPECS', 'SRPMS'):
        (top / sub).mkdir(parents=True)
    for item in ('liner_notes.te', 'liner_notes.fc', 'selinux_labels.py'):
        shutil.copyfile(policy / item, top / 'SOURCES' / item)
    shutil.copyfile(source / 'LICENSE', top / 'SOURCES/LICENSE')
    api.command(
        '/usr/bin/rpmbuild',
        '-bb',
        '--define',
        '_topdir ' + str(top),
        str(policy / 'liner-notes-selinux.spec'),
        timeout=450,
    )
    (rpm,) = (top / 'RPMS').glob('*/*.rpm')
    if rpm.is_symlink() or not 0 < rpm.stat().st_size <= LIMIT:
        raise ValueError('Unexpected candidate RPM file')
    version = api.command(RPM, '-qp', '--qf', '%{VERSION}-%{RELEASE}', rpm).stdout
    identity = api.command(RPM, '-qp', '--qf', NEVRA, rpm).stdout
    if (
        not re.fullmatch(r'[0-9]+(?:\.[0-9]+)+-[0-9]+\.el10', version)
        or identity != f'{NAME}-{version}.noarch'
        or rpm.name != identity + '.rpm'
    ):
        raise ValueError('Unexpected candidate package identity')
    if api.command(RPM, '-qp', '--qf', '%{FILEDIGESTALGO}', rpm).stdout != '8':
        raise ValueError('SHA-256 RPM file digests required')
    required_policy = 'selinux-policy-targeted >= ' + BASE_EVR.removesuffix('.noarch')
    if required_policy not in api.command(RPM, '-qp', '--requires', rpm).stdout.splitlines():
        raise ValueError('The candidate RPM does not declare its supported policy baseline')
    entries = api.command(RPM, '-qp', '--qf', '[%{FILENAMES}\t%{FILEDIGESTS}\n]', rpm).stdout
    records = {}
    for line in entries.splitlines():
        filename, digest = line.split('\t')
        path = Path(filename)
        if path in records or path not in PAYLOAD_PATHS:
            raise ValueError('Unexpected RPM payload path')
        records[path] = digest
    if not {PP, LABEL_TOOL, LICENSE_DIR / 'LICENSE'} <= records.keys() or not re.fullmatch(
        '[0-9a-f]{64}', records[PP]
    ):
        raise ValueError('Incomplete candidate RPM payload')
    return rpm, version, identity, records[PP]


def loaded_digest(api, work):
    if policy_modules(api) != [['200', 'liner_notes', 'pp']]:
        raise ValueError('Expected exactly one active HLL module at priority 200')
    with tempfile.TemporaryDirectory(dir=work) as export:
        api.command(MODULE, '-X', '200', '--hll', '--extract', 'liner_notes', cwd=export)
        return sha256(Path(export) / 'liner_notes.pp')


def verify_rpm_header(api, rpm):
    expected = api.command(RPM, '-qp', '--qf', '%{SHA256HEADER}', rpm).stdout
    actual = api.command(RPM, '-q', '--qf', '%{SHA256HEADER}', NAME).stdout
    if not re.fullmatch('[0-9a-f]{64}', expected) or actual != expected:
        raise ValueError('Installed RPM header differs from the candidate')


def verify_installed(api, work, rpm, identity, pp_digest):
    if (
        installed(api) != {identity}
        or PP.is_symlink()
        or not PP.is_file()
        or sha256(PP) != pp_digest
        or loaded_digest(api, work) != pp_digest
    ):
        raise ValueError(
            'Installed RPM, on-disk policy or active module differs from the candidate'
        )
    verify_rpm_header(api, rpm)
    api.command(RPM, '-V', NAME)
    if api.command('/usr/sbin/getenforce').stdout.strip() != 'Enforcing':
        raise ValueError('Enforcing mode changed')


def cleanup(api, work, rpm, identity, pp_digest):
    if DOMAIN.search(api.command('/usr/bin/ps', '-eZ').stdout):
        raise RuntimeError('Confined process remains; preserve policy and evidence for recovery')
    names = installed(api)
    if names and names != {identity}:
        raise RuntimeError('Installed RPM identity changed; preserve it for recovery')
    modules = policy_modules(api)
    if modules and loaded_digest(api, work) != pp_digest:
        raise RuntimeError('Active module ownership uncertain; preserve it for recovery')
    erase_failure = None
    if names:
        # A failing %post can leave an rpmdb entry; erase this candidate only.
        verify_rpm_header(api, rpm)
        try:
            run_policy_rpm(api.ENV, '-e', NAME)
        except (subprocess.CalledProcessError, RpmScriptletError) as error:
            if installed(api):
                raise
            # %postun can fail after the database entry was already erased.
            erase_failure = error
    if policy_modules(api):
        # A failing scriptlet could leave a module without an installed RPM.
        if installed(api) or loaded_digest(api, work) != pp_digest:
            raise RuntimeError('Cannot attribute remaining module to this candidate')
        api.command(MODULE, '-X', '200', '-r', 'liner_notes')
    clean_target(api)
    if erase_failure is not None:
        raise erase_failure


def service_checks(api, source, work):
    log = work / 'acceptance.log'
    try:
        with log.open('x', encoding='utf8') as stream:
            subprocess.run(
                [
                    '/usr/bin/python3',
                    '-I',
                    str(source / 'ci/selinux_native.py'),
                    '--designated-ci-vm',
                ],
                check=True,
                cwd=source,
                env=api.ENV,
                timeout=1200,
                stdout=stream,
                stderr=subprocess.STDOUT,
                text=True,
            )
    finally:
        if log.exists():
            print(log.read_text(encoding='utf8', errors='replace'), flush=True)
    return checked_workloads(log.read_text(encoding='utf8'))


def checked_workloads(log):
    reports = []
    for line in log.splitlines():
        if line.startswith('{"fixture":'):
            data = json.loads(line)
            if isinstance(data.get('checks'), list):
                reports.append(data['checks'])
    if len(reports) != 1:
        raise ValueError('Expected one real Enforcing workload report')
    entries = reports[0]
    required = {
        'bbs': ('Telnet/articles/mail/SQLite restart',),
        'web': ('HTTP login/article', 'original-data MAC denial'),
        'ssh': ('password/key', 'exec denial', 'key-label MAC denial'),
        'link': ('signed TLS import/export',),
        'transfer': ('real ZMODEM upload/download byte equality',),
        'admin': ('logical backup', 'structured restore'),
        'door': ('PTY/normal/abnormal/disconnect/MAC denial',),
        'door_broker': ('Enforcing identity/lifecycle/revocation/PTY/persistence/crash refusal',),
    }
    for key, phrases in required.items():
        if not any(
            isinstance(row.get(key), str) and all(p in row[key] for p in phrases) for row in entries
        ):
            raise ValueError('Missing Enforcing workload proof: ' + key)
    return {
        'allow_checks': ['bbs', 'ssh', 'web', 'link', 'transfer', 'backup-restore', 'door-broker'],
        'deny_checks': ['web-bbs-data', 'door-bbs-data', 'door-ssh-key', 'ssh-exec'],
    }


def accept(api, sha, source, work, rpm, identity, pp_digest):
    clean_target(api)
    tested_rpm = sha256(rpm)
    if api.current_main() != sha:
        raise ValueError('Main advanced before installation')
    try:
        run_policy_rpm(api.ENV, '-i', rpm)
        verify_installed(api, work, rpm, identity, pp_digest)
        run_policy_rpm(api.ENV, '-U', '--replacepkgs', rpm)
        verify_installed(api, work, rpm, identity, pp_digest)
        checks = service_checks(api, source, work)
        verify_installed(api, work, rpm, identity, pp_digest)
        if sha256(rpm) != tested_rpm:
            raise ValueError('Candidate RPM changed during acceptance')
        run_policy_rpm(api.ENV, '-e', NAME)
        clean_target(api)
    finally:
        cleanup(api, work, rpm, identity, pp_digest)
    return {
        **checks,
        'rpm_sha256': tested_rpm,
        'fresh_install': True,
        'rpm_reinstall': True,
        'rpm_removed': True,
        'enforcing': True,
        'acceptance': 'success',
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sha')
    args = parser.parse_args()
    if os.geteuid() != 0:
        raise ValueError('The installed helper requires its restricted sudo rule')
    api = acquisition()
    sha = api.validate_sha(args.sha)
    os.environ.clear()
    os.environ.update(api.ENV)
    os.umask(0o077)
    baseline(api)
    if sha != api.current_main():
        raise ValueError('Only current reviewed main is accepted')
    import fcntl
    import pwd

    account = pwd.getpwnam('liner_notes_ci')
    caller = pwd.getpwnam('ci-test')
    api.validate_account(
        account,
        caller,
        os.getgrouplist(account.pw_name, account.pw_gid),
        os.getgrouplist(caller.pw_name, caller.pw_gid),
    )
    api.safe_base()
    with (api.BASE / 'lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        clean_target(api)
        for path in (
            '/usr/bin/rpmbuild',
            '/usr/share/selinux/devel/Makefile',
            '/usr/bin/gcc',
            '/usr/bin/make',
        ):
            if not Path(path).is_file():
                raise ValueError('Missing build prerequisite: ' + path)
        for variants in (('lrz', 'rz'), ('lsz', 'sz')):
            if not any(shutil.which(name, path=api.ENV['PATH']) for name in variants):
                raise ValueError('Real lrzsz required')
        api.command('/usr/bin/python3', '-I', '-c', 'import aiohttp,cryptography')
        work = Path(tempfile.mkdtemp(prefix=sha[:12] + '-', dir=api.BASE))
        source = work / 'source'
        source.mkdir(mode=0o700)
        content = api.get(
            f'https://codeload.github.com/{api.REPOSITORY}/tar.gz/{sha}', 128 * 1024 * 1024
        )
        api.extract(content, source, sha)
        if sha256(Path(__file__)) != sha256(source / 'ci/selinux_rpm_root.py') or sha256(
            ACQUISITION
        ) != sha256(source / 'ci/selinux_root.py'):
            raise ValueError('Installed helpers differ from the reviewed commit')
        print(
            api.command('/usr/bin/make', '-j2', 'all', cwd=source, timeout=600).stdout, flush=True
        )
        rpm, version, identity, digest = build(api, source, work)
        with protected_entrypoints(api, work):
            result = accept(api, sha, source, work, rpm, identity, digest)
        result.update(
            source_sha=sha,
            archive_sha256=hashlib.sha256(content).hexdigest(),
            policy_sha256=digest,
            runtime_sha256=sha256(source / 'runtime'),
            rpm_filename=rpm.name,
            rpm_size=rpm.stat().st_size,
            policy_version=version,
            baseline_policy_nevra='selinux-policy-targeted-' + BASE_EVR,
            rocky_version='10.2',
            host_entrypoints_preserved=True,
        )
        if sha != api.current_main():
            raise ValueError('Main advanced before the candidate handoff')
        print('LINER_SELINUX_RPM ' + base64.b64encode(rpm.read_bytes()).decode('ascii'), flush=True)
        print(json.dumps(result), flush=True)


if __name__ == '__main__':
    main()
