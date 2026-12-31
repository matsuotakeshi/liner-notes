#!/usr/bin/env python3
"""Build and inspect 32-bit candidates on the designated CI guests."""

import argparse
from importlib import metadata
import json
import os
from pathlib import Path
import platform
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from release_manifest import PLATFORMS, sha256, verify
from verify_release_set import check_build_info, check_sha256sums

GUESTS = {
    'freebsd14-i386': ('freebsd14-i386', 'i386'),
    'debian12-i386': ('debian12-i386', 'i386'),
    'opensuse-i586': ('opensuse-tumbleweed-i586', 'i586'),
}
TOOLS = (
    'liner-notes',
    'liner-notes-vaultctl',
    'liner-notes-memberctl',
    'liner-notes-dbconvert',
    'liner-notes-door-lock',
)
LINUX_FLAGS = '-D_FILE_OFFSET_BITS=64 -D_TIME_BITS=64'


def verify_candidate(directory, target, source):
    name, architecture = GUESTS[target]
    if directory.is_symlink() or not directory.is_dir():
        raise ValueError('Missing native candidate directory')
    manifest = verify(
        SimpleNamespace(
            manifest=str(directory / 'RELEASE-MANIFEST.json'),
            platform=name,
            source_sha=source,
            version=None,
        )
    )
    check_sha256sums(directory, manifest)
    build_info = check_build_info(directory, source)
    if (build_info.get('platform'), build_info.get('architecture'), build_info.get('version')) != (
        name,
        architecture,
        manifest['version'],
    ):
        raise ValueError('32-bit package provenance and manifest differ')
    report = directory / 'X86-CANDIDATE.json'
    if report.is_symlink() or not report.is_file():
        raise ValueError('Missing native candidate report')
    record = json.loads(report.read_text(encoding='utf8'))
    if (
        record.get('source_sha'),
        record.get('platform'),
        record.get('architecture'),
        record.get('version'),
    ) != (source, name, architecture, manifest['version']):
        raise ValueError('Native candidate report differs from the manifest')
    if record.get('checks') != dict.fromkeys(
        ('elf32', 'dependencies', 'make-check', 'ssh'), 'passed'
    ):
        raise ValueError('Native candidate is missing build or regression evidence')


def output(*args):
    return subprocess.check_output(args, text=True, timeout=30).strip()


def run(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


def optional_output(*args):
    try:
        return output(*args) or None
    except (OSError, subprocess.SubprocessError):
        return None


def freebsd_link_tls(interpreter, source):
    # Only run a versioned system Python, never the launcher or a shell command.
    observed = None
    if interpreter and re.fullmatch(r'/usr/local/bin/python3\.[0-9]+', interpreter):
        observed = optional_output(
            interpreter, '-I', '-B', '-c', 'import ssl; print(ssl.OPENSSL_VERSION)'
        )
    return dict(interpreter=interpreter, source=source, openssl=observed)


def freebsd_packaged_link_tls(package):
    # Read the packaged command without running it. Its interpreter can differ
    # from the preflight result if the Ports Python flavor changes.
    launcher = output('tar', '-xOf', str(package), '*/bin/liner-notes-link')
    match = re.search(r'^exec "(/usr/local/bin/python3\.[0-9]+)" -B ', launcher, re.MULTILINE)
    return freebsd_link_tls(match[1] if match else None, 'packaged_link_launcher')


def platform_tools(target, arch):
    if target == 'freebsd14-i386':
        if (
            platform.system() != 'FreeBSD'
            or platform.machine() != 'i386'
            or not platform.release().startswith('14.')
        ):
            raise ValueError('FreeBSD 14 i386 required')
        os_version = output('freebsd-version', '-u')
        manager = output('pkg', '--version')
        compiler = 'cc'
    else:
        release = platform.freedesktop_os_release()
        os_version = release['PRETTY_NAME'] + ' (' + release.get('VERSION_ID', '?') + ')'
        if target == 'debian12-i386':
            if (
                release.get('ID') != 'debian'
                or release.get('VERSION_ID') != '12'
                or output('dpkg', '--print-architecture') != arch
            ):
                raise ValueError('Debian 12 i386 required')
            manager = output('dpkg', '--version').splitlines()[0]
            compiler = 'clang'
        else:
            if release.get('ID') != 'opensuse-tumbleweed' or not re.fullmatch(
                r'20[0-9]{6}', release.get('VERSION_ID', '')
            ):
                raise ValueError('openSUSE Tumbleweed snapshot required')
            manager = output('zypper', '--version') + ' / ' + output('rpm', '--version')
            compiler = 'gcc'
    return os_version, manager, compiler


def record_libraries(result):
    for dependency in ('aiohttp', 'cryptography', 'paramiko'):
        try:
            result['libraries'][dependency] = metadata.version(dependency)
        except metadata.PackageNotFoundError:
            result['libraries'][dependency] = 'missing'
    if shutil.which('pkg-config'):
        for dependency in ('openssl', 'sqlite3', 'libssh'):
            probe = subprocess.run(
                ['pkg-config', '--modversion', dependency],
                text=True,
                capture_output=True,
                timeout=15,
            )
            result['libraries'][dependency] = (
                probe.stdout.strip() if probe.returncode == 0 else 'missing'
            )


def record_freebsd_ports(result, os_version):
    suffix = re.search(r'-p([0-9]+)$', os_version)
    result['freebsd_base'] = dict(
        userland=os_version,
        patch_suffix=int(suffix[1]) if suffix else None,
        openssl=optional_output('/usr/bin/openssl', 'version'),
    )
    python = optional_output(
        '/usr/bin/make',
        '-C',
        str(ROOT / 'ports/comms/liner-notes'),
        'PORTSDIR=/usr/ports',
        'PYTHON_VERSION=python3.12',
        '-V',
        'PYTHON_CMD',
    )
    result['link_python_tls'] = freebsd_link_tls(python, 'ports_configuration')
    framework = Path('/usr/ports/Mk/bsd.port.mk')
    if framework.is_file():
        result['ports_framework_sha256'] = sha256(framework)
        if shutil.which('git') and (framework.parents[1] / '.git').exists():
            result['ports_revision'] = output('git', '-C', '/usr/ports', 'rev-parse', 'HEAD')


def inventory(target):
    if struct.calcsize('P') != 4 or platform.machine() not in (
        'i386',
        'i486',
        'i586',
        'i686',
        'x86_64',
    ):
        raise ValueError('32-bit x86 userland required')
    name, arch = GUESTS[target]
    os_version, manager, compiler = platform_tools(target, arch)
    result = dict(
        platform=name,
        architecture=arch,
        os_version=os_version,
        kernel=platform.release(),
        compiler=output(compiler, '--version').splitlines()[0],
        package_manager=manager,
        libraries={},
    )
    record_libraries(result)
    if target == 'freebsd14-i386':
        record_freebsd_ports(result, os_version)
    print(json.dumps(result), flush=True)
    return result, compiler


def extract_payload(path, target, tmp):
    tree = Path(tmp)
    if target == 'freebsd14-i386':
        run('tar', '-xf', str(path), '-C', tmp)
    elif target == 'debian12-i386':
        run('dpkg-deb', '-x', str(path), tmp)
    else:
        archive = tree / 'payload.cpio'
        with archive.open('wb') as stream:
            run('rpm2cpio', str(path), stdout=stream)
        with archive.open('rb') as stream:
            run('cpio', '--quiet', '-idm', '--no-absolute-filenames', cwd=tree, stdin=stream)
        archive.unlink()
    return tree


def verify_x86_binary(file, header, target, package):
    if (
        len(header) != 20
        or header[4:6] != b'\x01\x01'
        or struct.unpack_from('<H', header, 18) != (3,)
    ):
        raise ValueError('Package contains a non-x86 ELF32 file: ' + file.name)
    if package != 'liner-notes':
        raise ValueError('Unexpected ELF in architecture-independent package: ' + package)
    run('file', str(file))
    run('readelf', '-h', str(file))
    interpreter = (
        '/libexec/ld-elf.so.1' if target == 'freebsd14-i386' else '/lib/ld-linux.so.2'
    )
    if f'Requesting program interpreter: {interpreter}]' not in output(
        'readelf', '-l', str(file)
    ):
        raise ValueError('Unexpected native ELF interpreter: ' + file.name)
    linked = output('ldd', str(file))
    if 'not found' in linked or 'cannot open' in linked:
        raise ValueError('Unresolved ELF dependency: ' + linked)
    return linked


def verify_payload(path, target, package, info):
    with tempfile.TemporaryDirectory(prefix='liner-x86-payload-') as tmp:
        tree = extract_payload(path, target, tmp)
        binaries = []
        for file in sorted(tree.rglob('*')):
            if file.is_symlink() or not file.is_file():
                continue
            with file.open('rb') as stream:
                header = stream.read(20)
            if not header.startswith(b'\x7fELF'):
                continue
            linked = verify_x86_binary(file, header, target, package)
            relative = file.relative_to(tree).as_posix()
            binaries.append(file.name)
            info[relative] = linked
        if package == 'liner-notes' and not set(TOOLS) <= set(binaries):
            raise ValueError('Core package is missing required ELF32 tools')


def freebsd_package(source, digest, dest):
    with tempfile.TemporaryDirectory(prefix='freebsd-pkg-', dir=Path.home() / 'ci') as tmp:
        work = Path(tmp)
        shutil.copyfile(ROOT.parent / 'source.tar.gz', work / 'source.tar.gz')
        run(
            '/bin/sh',
            str(ROOT / 'ci/build-freebsd-package.sh'),
            tmp,
            source,
            digest,
            'freebsd14-i386',
        )
        for path in (work / 'artifacts').iterdir():
            if path.suffix == '.pkg' or path.name.startswith('FREEBSD-') or path.name == 'distinfo':
                shutil.copyfile(path, dest / path.name)
    return {'liner-notes': next(dest.glob('*.pkg'))}


def debian_packages():
    changelog = ROOT / 'debian/changelog'
    old = changelog.read_text(encoding='utf8')
    version = output('dpkg-parsechangelog', '-S', 'Version')
    changelog.write_text(
        old.replace('(' + version + ')', '(' + version + '~deb12)', 1), encoding='utf8'
    )
    try:
        run(
            'dpkg-buildpackage',
            '-b',
            '-us',
            '-uc',
            env=dict(os.environ, LINER_DEBIAN12_I386='1'),
        )
    finally:
        changelog.write_text(old, encoding='utf8')
    files = sorted(ROOT.parent.glob('*~deb12_*.deb'))

    def headers(path):
        return [
            output('dpkg-deb', '-f', str(path), field)
            for field in ('Package', 'Version', 'Architecture')
        ]
    return files, headers


def opensuse_packages():
    rpmdir = ROOT.parent / 'rpm-build'
    with tarfile.open(ROOT.parent / 'source.tar.gz', 'r:gz') as source:
        (ROOT / 'SOURCE-MANIFEST').write_text(
            ''.join(f'{p.name}\n' for p in source if p.isfile()), encoding='utf8'
        )
    run(sys.executable, 'scripts/build-rpm.py', '--suse-i586', str(rpmdir))
    files = sorted((rpmdir / 'RPMS').glob('*/*.rpm'))

    def headers(path):
        return output(
            'rpm', '-qp', '--qf', '%{NAME} %{VERSION}-%{RELEASE} %{ARCH}', str(path)
        ).split()
    return files, headers


def linux_packages(target, dest):
    if target == 'debian12-i386':
        files, headers = debian_packages()
    else:
        files, headers = opensuse_packages()

    platform_id, arch = GUESTS[target]
    packages = {}
    versions = set()
    for path in files:
        name, version, actual_arch = headers(path)
        if target == 'debian12-i386' and name == 'liner-notes-dbgsym':
            continue  # Debug package is not a distribution candidate.
        expected = (
            arch if name == 'liner-notes' else 'all' if target == 'debian12-i386' else 'noarch'
        )
        if name not in PLATFORMS[platform_id] or name in packages or actual_arch != expected:
            raise ValueError(
                'Unexpected native package identity: ' + str((name, version, actual_arch))
            )
        versions.add(version)
        packages[name] = dest / path.name
        shutil.copyfile(path, packages[name])
    if set(packages) != set(PLATFORMS[platform_id]) or len(versions) != 1:
        raise ValueError('Missing or inconsistent native packages')
    return packages


def check_compiler_abi(target, compiler, dest):
    flags = [] if target == 'freebsd14-i386' else LINUX_FLAGS.split()
    abi_probe = dest.parent / 'abi-test'
    run(
        compiler,
        '-std=c11',
        '-Wall',
        '-Wextra',
        '-Werror',
        *flags,
        'tests/test_x86_abi.c',
        '-o',
        str(abi_probe),
    )
    run(str(abi_probe))


def package_version(target, packages):
    base_version = json.loads((ROOT / 'docs/manual/manifest.json').read_text(encoding='utf8'))[
        'version'
    ]
    version = base_version
    if target == 'debian12-i386':
        version = output('dpkg-deb', '-f', str(packages['liner-notes']), 'Version')
    elif target == 'opensuse-i586':
        version = output(
            'rpm', '-qp', '--qf', '%{VERSION}-%{RELEASE}', str(packages['liner-notes'])
        )
    if version.split('-', 1)[0] != base_version:
        raise ValueError('Package version is inconsistent with the source manual')
    return version


def write_build_records(dest, packages, info, source, digest, version):
    run(
        sys.executable,
        'scripts/release_manifest.py',
        'create',
        '--platform',
        info['platform'],
        '--source-sha',
        source,
        '--version',
        version,
        '--directory',
        str(dest),
        *(
            arg
            for name, package in sorted(packages.items())
            for arg in ('--package', f'{name}={package.name}')
        ),
    )
    (dest / 'SHA256SUMS').write_text(
        ''.join(f'{sha256(p)}  {p.name}\n' for p in packages.values()), encoding='ascii'
    )
    (dest / 'BUILD-INFO.txt').write_text(
        f'source_sha={source}\nsource_archive_sha256={digest}\n'
        f'platform={info["platform"]}\nversion={version}\narchitecture={info["architecture"]}\n',
        encoding='ascii',
    )


def update_roundtrip_database(dest):
    run(
        sys.executable,
        'tests/test_x86_database.py',
        'update',
        './runtime',
        '--input',
        str(ROOT.parent / 'x86-amd64-backup.tar.gz'),
        '--output',
        str(dest / 'sqlite-roundtrip.tar.gz'),
    )


def write_candidate(dest, info, source, version, links):
    supported = dict(
        info,
        source_sha=source,
        version=version,
        dependencies=links,
        checks={
            'elf32': 'passed',
            'dependencies': 'passed',
            'make-check': 'passed',
            'ssh': 'passed',
        },
        pending=[
            'service-lifecycle',
            'upgrade',
            'reinstall',
            'remove',
            'restore',
            'sqlite-roundtrip',
            'cross-arch-link',
        ],
    )
    (dest / 'X86-CANDIDATE.json').write_text(
        json.dumps(supported, indent=2) + '\n', encoding='utf8'
    )


def build(target, source, info, compiler):
    if os.geteuid() == 0 or (ROOT / '.ci-source-sha').read_text(encoding='ascii').strip() != source:
        raise ValueError('Expected an unprivileged native worker with the exact source tree')
    dest = ROOT.parent / 'x86-packages'
    dest.mkdir(mode=0o700)
    digest = sha256(ROOT.parent / 'source.tar.gz')
    check_compiler_abi(target, compiler, dest)
    packages = (
        freebsd_package(source, digest, dest)
        if target == 'freebsd14-i386'
        else linux_packages(target, dest)
    )
    if target == 'freebsd14-i386':
        info['link_python_tls'] = freebsd_packaged_link_tls(packages['liner-notes'])
    version = package_version(target, packages)
    links = {}
    for name, package in sorted(packages.items()):
        verify_payload(package, target, name, links)
    write_build_records(dest, packages, info, source, digest, version)
    test_runtime(target, compiler)
    update_roundtrip_database(dest)
    write_candidate(dest, info, source, version, links)


def test_runtime(target, compiler):
    flags = [] if target == 'freebsd14-i386' else LINUX_FLAGS.split()
    make = [
        'make',
        'CC=' + compiler,
        'CPPFLAGS=' + ' '.join(flags),
        'PYTHON=' + sys.executable,
        'SSH_CFLAGS=-DLINER_SSH ' + output('pkg-config', '--cflags', 'libssh'),
        'SSH_LIBS=' + output('pkg-config', '--libs', 'libssh'),
    ]
    if target == 'freebsd14-i386':
        make.extend(
            ['SQLITE_CFLAGS=-I/usr/local/include', 'SQLITE_LIBS=-L/usr/local/lib -lsqlite3']
        )
    else:
        make.extend(['SQLITE_CFLAGS=', 'SQLITE_LIBS=-lsqlite3'])
    # Never reuse a package-built runtime with a different command-line ABI.
    run('make', 'clean')
    run(*make, '-j2', 'all')
    run(*make, 'check')
    run(*make, 'test-web', 'test-stage73', 'test-stage74')
    run(sys.executable, 'tests/test_ssh_transport.py', './runtime')
    engines = (
        Path.home() / 'liner-notes-deps/lrzsz-0.13.1/local/bin'
        if target != 'freebsd14-i386'
        else Path('/usr/local/bin')
    )
    transfer = (*make, 'test-zmodem', 'LRZ=' + str(engines / 'lrz'), 'LSZ=' + str(engines / 'lsz'))
    if target == 'opensuse-i586':
        # The oversize rejection test uses a 1 GiB + 1 KiB payload. The
        # guest's /tmp can be a smaller tmpfs shared with live SQLite files.
        with tempfile.TemporaryDirectory(prefix='z-', dir=Path.home() / 'ci') as scratch:
            if shutil.disk_usage(scratch).free < 2 * 1024**3:
                raise RuntimeError('ZMODEM test workspace needs 2 GiB free')
            run(*transfer, env=dict(os.environ, TMPDIR=scratch))
    else:
        run(*transfer)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=('inventory', 'core', 'package'))
    parser.add_argument('target', choices=GUESTS)
    parser.add_argument('source_sha')
    args = parser.parse_args()
    info, compiler = inventory(args.target)
    if args.mode == 'package':
        build(args.target, args.source_sha, info, compiler)
    elif args.mode == 'core':
        flags = [] if args.target == 'freebsd14-i386' else LINUX_FLAGS.split()
        run(
            compiler,
            '-std=c11',
            '-Wall',
            '-Wextra',
            '-Werror',
            *flags,
            'tests/test_x86_abi.c',
            '-o',
            'abi-test',
        )
        run('./abi-test')
        test_runtime(args.target, compiler)


if __name__ == '__main__':
    main()
