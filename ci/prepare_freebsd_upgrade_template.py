#!/usr/local/bin/python3.12 -I
"""Explicit, one-time TEST VM setup after main review and separate approval.

No host packages/services are changed. Internet access exists only for installing
dependencies into a new bootstrap jail. Acceptance uses an offline VNET clone.
Never run this from a checkout writable by the CI account.
"""

import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import stat
import sys
import tempfile

SOURCE = Path(__file__).resolve().parents[1]
for candidate in (
    SOURCE / 'ci/freebsd_upgrade_root.py',
    SOURCE / 'ci/selinux_root.py',
    SOURCE / 'ci/freebsd_fixture_permissions.py',
    Path(__file__).resolve(),
):
    for path in (candidate, *candidate.parents):
        info = path.lstat()
        if stat.S_ISLNK(info.st_mode) or info.st_uid != 0 or info.st_mode & 0o022:
            raise SystemExit(
                'One-time root setup must use root-owned, non-writable reviewed source'
            )
sys.path.insert(0, str(SOURCE / 'ci'))
import freebsd_upgrade_root as shared
from freebsd_fixture_permissions import package_install_argv

BASE_URL = 'https://download.freebsd.org/releases/amd64/amd64/15.1-RELEASE/base.txz'
BASE_SHA256 = '3768988b151c20f965679062b065c63a977d6bbb9f47fd83695ec2c40790c18f'
OFFICIAL_BASELINES = {
    '0.74.1': (
        'f9983e14dc70034d500677f1163b73830440551a',
        'b38be5af01a943003c78fabe8e95bc5f860432af7ee222df1d81ea1ed737c6cb',
    ),
    '0.75': (
        'e50d36039d52645f23598655e75a49172ddf80ea',
        'eb04999e398f520f8a55d78a751c5362c3d46e079679bdd82bfc115a427c859a',
    ),
    '0.76': (
        '66b157e7b76a9e0be23fd870de63adc5afbddc58',
        '2e483a0823a21262054ec8439ad77aa706523e082c55369eba79d2d6d199a4ac',
    ),
    '0.76.3': (
        '8927afe3be7e72f2f194706bc6327e18c8b04af3',
        'bb3e1b80e33a9fbe91610828d35f5ca8c4731d0cde45462ac179af6f3cbbb6bb',
    ),
    '0.77': (
        '2cff97172faaf45931c9a89f301352737923158c',
        '82826d496a8830f349dc3572b97582bd2004091697d609c6dab2c65dbe5f32f7',
    ),
    '0.76.4': (
        '56646e06d6a6234b052bb8b7a7b15254268c693a',
        '6b467bb1cb8d0c9638bd074095cc5ea84c8557a1ce991404cba90d5ece595776',
    ),
}


def main():
    require, command = shared.require, shared.command
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source_sha', help='Exact reviewed main commit')
    parser.add_argument(
        '--baseline',
        choices=OFFICIAL_BASELINES,
        default='0.74.1',
        help='Official package installed in the isolated test template',
    )
    parser.add_argument(
        '--stage',
        action='store_true',
        help='Prepare a sibling template without replacing the active one',
    )
    args = parser.parse_args()
    sha, old_version = args.source_sha, args.baseline
    require(re.fullmatch(r'[0-9a-f]{40}', sha), 'Exact reviewed main SHA required')
    old_source, old_sha256 = OFFICIAL_BASELINES[old_version]
    old_url = f'https://github.com/{shared.REPO}/releases/download/v{old_version}/liner-notes-{old_version}.pkg'
    require(os.geteuid() == 0 and sys.platform.startswith('freebsd'), 'FreeBSD root setup required')
    os.environ.clear()
    os.environ.update(shared.ENV)
    os.umask(0o077)
    require(
        re.search(r'\binet 10\.0\.0\.50\b', command('/sbin/ifconfig', '-a')),
        'Designated test VM only',
    )
    require(
        command('/usr/bin/uname', '-r').startswith('15.1-')
        and command('/usr/bin/uname', '-m') == 'amd64',
        'This pinned template is FreeBSD 15.1 amd64 only',
    )
    for name in (
        'prepare_freebsd_upgrade_template.py',
        'freebsd_upgrade_root.py',
        'selinux_root.py',
        'freebsd_fixture_permissions.py',
    ):
        shared.trusted(SOURCE / 'ci' / name)
    spec = importlib.util.spec_from_file_location('trusted_source', SOURCE / 'ci/selinux_root.py')
    source_api = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(source_api)
    require(source_api.current_main() == sha, 'Main advanced; review current source before setup')
    # Bind every privileged script read from this root-owned checkout to the
    # independently downloaded main tree; a CLI SHA by itself is insufficient.
    parent = shared.TEMPLATE.parent
    destination = parent / f'freebsd-template-{old_version}' if args.stage else shared.TEMPLATE
    shared.trusted(parent.parent, True)
    parent.mkdir(mode=0o700, exist_ok=True)
    shared.trusted(parent, True)
    require(not parent.stat().st_mode & 0o077, 'Private template parent required')
    require(
        not destination.exists() and not destination.is_symlink(),
        'Never overwrite an existing template',
    )
    work = Path(tempfile.mkdtemp(prefix='bootstrap-' + sha[:12] + '-', dir=parent))
    shared.DIAGNOSTIC = work / 'setup.log'
    reviewed = work / 'reviewed'
    reviewed.mkdir()
    source_api.extract(
        source_api.get(
            'https://codeload.github.com/' + shared.REPO + '/tar.gz/' + sha, 128 * 1024**2
        ),
        reviewed,
        sha,
    )
    for name in (
        'prepare_freebsd_upgrade_template.py',
        'freebsd_upgrade_root.py',
        'selinux_root.py',
        'freebsd_fixture_permissions.py',
    ):
        require(
            (reviewed / 'ci' / name).read_bytes() == (SOURCE / 'ci' / name).read_bytes(),
            'Installed setup source differs from reviewed main',
        )
    require(
        shutil.disk_usage(parent).free > 8 * 1024**3,
        'At least 8 GiB free required before bootstrap',
    )
    for name, url, expected, limit in [
        ('base.txz', BASE_URL, BASE_SHA256, 512 * 1024**2),
        ('old.pkg', old_url, old_sha256, 64 * 1024**2),
    ]:
        content = source_api.get(url, limit)
        require(
            hashlib.sha256(content).hexdigest() == expected, 'Pinned official download hash differs'
        )
        (work / name).write_bytes(content)
    candidate = work / 'template'
    candidate.mkdir(mode=0o700)
    root = candidate / 'root'
    root.mkdir(mode=0o755)
    command('/usr/bin/tar', '-xpf', work / 'base.txz', '-C', root, timeout=300)
    shared.validate_jail_paths(root)
    shared.make_jail_root_searchable(root)
    (root / 'ci').mkdir(mode=0o755)
    shutil.copyfile(work / 'old.pkg', root / 'ci/old.pkg')
    shutil.copyfile('/etc/resolv.conf', root / 'etc/resolv.conf')
    (root / 'etc/rc.conf').write_text(
        'sshd_enable="NO"\nliner_notes_enable="NO"\nliner_notes_web_enable="NO"\n'
    )
    jail = 'liner-bootstrap-' + sha[:12]
    mounted, created = False, False
    host_packages = command('/usr/local/sbin/pkg', 'query', '%n %v %o')
    try:
        command('/sbin/mount', '-t', 'devfs', '-o', 'ruleset=4', 'devfs', root / 'dev')
        mounted = True
        command(
            '/usr/sbin/jail',
            '-c',
            'name=' + jail,
            'path=' + str(root),
            'host.hostname=liner-bootstrap.invalid',
            'ip4.addr=10.0.0.50',
            'ip6=disable',
            'persist',
            'allow.raw_sockets=0',
            'allow.mount=0',
            'enforce_statfs=2',
        )
        created = True
        command(
            '/usr/sbin/jexec',
            jail,
            *package_install_argv(
                ['/usr/bin/env', 'ASSUME_ALWAYS_YES=yes', '/usr/sbin/pkg', 'bootstrap', '-y']
            ),
            timeout=300,
        )
        metadata = json.loads(command('/usr/bin/tar', '-xOf', work / 'old.pkg', '+MANIFEST'))
        require(
            metadata['name'] == 'liner-notes'
            and metadata['version'] == old_version
            and metadata['origin'] == 'comms/liner-notes',
            'Pinned package identity differs',
        )
        dependencies = sorted(
            set(metadata.get('deps', {}))
            | {'python312', 'py312-aiohttp', 'py312-cryptography', 'sqlite3', 'lrzsz', 'libssh'}
        )
        require(
            all(re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_+.-]*', n) for n in dependencies),
            'Unexpected dependency name',
        )
        command(
            '/usr/sbin/jexec',
            jail,
            *package_install_argv(['/usr/local/sbin/pkg', 'install', '-y', *dependencies]),
            timeout=900,
        )
        command(
            '/usr/sbin/jexec',
            jail,
            *package_install_argv(['/usr/local/sbin/pkg', 'add', '/ci/old.pkg']),
            timeout=300,
        )
        require(
            stat.S_IMODE((root / 'usr/local/sbin').stat().st_mode) == 0o755,
            'Package executable directory must be publicly searchable',
        )
        inventory = command('/usr/sbin/jexec', jail, '/usr/local/sbin/pkg', 'query', '%n %v %o')
        require(
            all(
                p.is_dir() and not p.is_symlink() for p in (root / 'var/db/liner-notes').rglob('*')
            ),
            'Initial installation unexpectedly created BBS data; retain and inspect',
        )
        result = command('/usr/sbin/jexec', jail, '/bin/ps', '-ax', '-o', 'command=')
        require(
            '/usr/local/sbin/liner-notes ' not in result and ' -m webui ' not in result,
            'Template unexpectedly started a BBS service',
        )
    finally:
        if created:
            command('/usr/sbin/jail', '-r', jail)
        if mounted:
            command('/sbin/umount', root / 'dev')
    require(
        command('/usr/local/sbin/pkg', 'query', '%n %v %o') == host_packages,
        'Host package inventory changed',
    )
    # Delete only the fixed synthetic staging directory after jail/devfs cleanup;
    # it contains solely the verified old package copied above.
    require(
        (root / 'ci').resolve() == root.resolve() / 'ci' and not (root / 'ci').is_symlink(),
        'Unsafe staging cleanup path',
    )
    (root / 'ci/old.pkg').unlink()
    (root / 'ci').rmdir()
    (root / 'etc/resolv.conf').write_text('# Acceptance clones use offline VNET loopback only.\n')
    shutil.copyfile(work / 'old.pkg', candidate / 'old.pkg')
    (candidate / 'template.json').write_text(
        json.dumps(
            {
                'old_version': old_version,
                'old_package_sha256': old_sha256,
                'old_release_source_sha': old_source,
            },
            indent=2,
        )
        + '\n'
    )
    (work / 'SETUP.json').write_text(
        json.dumps(
            {
                'source_sha': sha,
                'old_source_sha': old_source,
                'old_package_sha256': old_sha256,
                'base_sha256': BASE_SHA256,
                'host_packages_unchanged': True,
                'template_inventory': inventory.splitlines(),
            },
            indent=2,
        )
        + '\n'
    )
    candidate.rename(destination)
    print(
        'Prepared root-private FreeBSD template; host packages/services unchanged. Acceptance has not run.'
    )


if __name__ == '__main__':
    try:
        main()
    except Exception as error:
        shared.diagnostic(
            {'result': 'bootstrap-failed', 'type': type(error).__name__, 'detail': str(error)}
        )
        print(
            'Template bootstrap failed; private diagnostic retained; host services were not operated.',
            file=sys.stderr,
        )
        raise SystemExit(1)
