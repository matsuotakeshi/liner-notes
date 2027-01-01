#!/usr/bin/env python3
"""Exercise the installed Linux ELF32 package with its ELF64 peer in a disposable CI container."""

import argparse
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

from x86_package import output, sha256, verify_candidate

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = Path('/usr/sbin/liner-notes')
LINK = Path('/usr/bin/liner-notes-link')
LINK_PACKAGES = ('liner-notes', 'liner-notes-link')


def verify_peer(fixture, source):
    peer = fixture / 'x86-amd64-runtime'
    if (fixture / 'x86-amd64-runtime.source-sha').read_text().strip() != source or (
        fixture / 'x86-amd64-runtime.sha256'
    ).read_text().split() != [sha256(peer), peer.name]:
        raise ValueError('The ELF64 peer does not match the source SHA or its build digest')
    return peer


def check_container(target):
    """Require a disposable target with the expected package architecture before any probe."""
    if (
        not Path('/.dockerenv').is_file()
        or os.geteuid() != 0
        or Path('/run/systemd/system').exists()
        or os.environ.get(
            'LINER_DISPOSABLE_X86_' + ('DEBIAN' if target == 'debian12-i386' else 'SUSE')
        )
        != '1'
    ):
        raise ValueError('A dedicated disposable x86 package container is required')
    release = platform.freedesktop_os_release()
    if target == 'debian12-i386':
        if (
            release.get('ID'),
            release.get('VERSION_ID'),
            output('dpkg', '--print-architecture'),
        ) != ('debian', '12', 'i386'):
            raise ValueError('Expected Debian 12 i386')
        query = ['dpkg-query', '-W', '-f=${Version}']
    else:
        if (
            release.get('ID') != 'opensuse-tumbleweed'
            or output('rpm', '-q', '--qf', '%{ARCH}', 'liner-notes') != 'i586'
        ):
            raise ValueError('Expected openSUSE Tumbleweed i586')
        query = ['rpm', '-q', '--qf', '%{VERSION}-%{RELEASE}']
    return release, query


def installed_candidate(target, source, query):
    """Verify the native build and both installed package versions before staging the peer."""
    candidates = Path('/candidates')
    verify_candidate(candidates, target, source)
    manifest = json.loads((candidates / 'RELEASE-MANIFEST.json').read_text())
    native = json.loads((candidates / 'X86-CANDIDATE.json').read_text())
    for name in LINK_PACKAGES:
        if output(*query, name) != manifest['version']:
            raise ValueError('Installed package version differs from candidate: ' + name)
    return manifest, native


def run_link_test(source):
    """Run as nobody with a temporary peer copy, then return the verified original path."""
    import pwd  # The installed runtime experiment runs in Linux containers.

    account = pwd.getpwnam('nobody')
    peer = verify_peer(Path('/fixture'), source)
    with tempfile.TemporaryDirectory(prefix='x86-link-peer-') as tmp:
        local = Path(tmp) / 'runtime'
        shutil.copyfile(peer, local)
        local.chmod(0o555)
        Path(tmp).chmod(0o755)
        # Both stations and both TLS daemons run without OS privileges.
        subprocess.run(
            [
                sys.executable,
                '-B',
                str(ROOT / 'tests/test_link_service.py'),
                str(RUNTIME),
                '--amd64-peer',
                str(local),
                '--link-cli',
                str(LINK),
            ],
            user=account.pw_uid,
            group=account.pw_gid,
            extra_groups=[],
            env=dict(os.environ, HOME='/tmp'),
            check=True,
        )
    return peer


def exercise(target, source):
    release, query = check_container(target)
    manifest, native = installed_candidate(target, source, query)
    peer = run_link_test(source)
    record = dict(
        schema=1,
        platform=manifest['platform'],
        source_sha=source,
        version=manifest['version'],
        packages={name: manifest['packages'][name]['sha256'] for name in LINK_PACKAGES},
        native_os_version=native['os_version'],
        link_test_os_version=release['PRETTY_NAME'],
        link_test_os_id=release['VERSION_ID'],
        elf32_sha256=sha256(RUNTIME),
        elf64_sha256=sha256(peer),
        link_cli=str(LINK),
        checks={'cross-arch-link': 'passed'},
    )
    Path('/evidence/X86-LINK.json').write_text(json.dumps(record, indent=2) + '\n', encoding='utf8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('target', choices=['debian12-i386', 'opensuse-i586'])
    args = parser.parse_args()
    exercise(args.target, os.environ['SOURCE_SHA'])
