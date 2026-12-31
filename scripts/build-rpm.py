#!/usr/bin/env python3
"""Build RPM/SRPM in a new workspace without installing or starting anything."""

import argparse
from pathlib import Path
import subprocess
import tarfile
import io
import platform
import struct

ROOT = Path(__file__).resolve().parents[1]


def _new_buildroot(output):
    top = output.absolute()
    top.mkdir(mode=0o700)  # Never reuse a buildroot containing someone else's data.
    for name in ('SOURCES', 'SPECS', 'BUILD', 'BUILDROOT', 'RPMS', 'SRPMS'):
        (top / name).mkdir()
    return top


def _source_files():
    manifest = ROOT / 'SOURCE-MANIFEST'
    if manifest.exists():
        return manifest.read_text(encoding='utf8').splitlines()
    return (
        subprocess.check_output(
            ['git', 'ls-files', '-z', '--cached', '--others', '--exclude-standard'], cwd=ROOT
        )
        .decode()
        .split('\0')
    )


def _write_source_archive(top, stem):
    tracked = _source_files()
    included = []
    with tarfile.open(top / 'SOURCES' / (stem + '.tar.gz'), 'w:gz') as archive:
        for name in sorted(set(tracked) - {'', 'SOURCE-MANIFEST'}):
            if Path(name).is_absolute() or '..' in Path(name).parts:
                raise ValueError('Unsafe source manifest entry')
            path = ROOT / name
            if path.is_symlink():
                raise ValueError('Unexpected source symlink: ' + name)
            if path.is_file():
                archive.add(path, arcname=stem + '/' + name, recursive=False)
                included.append(name)
        data = ('\n'.join(included) + '\n').encode('utf8')
        info = tarfile.TarInfo(stem + '/SOURCE-MANIFEST')
        info.size = len(data)
        info.mode = 0o644
        archive.addfile(info, io.BytesIO(data))


def _build_rpms(top, suse_i586):
    target = ['--target', 'i586-suse-linux'] if suse_i586 else []
    subprocess.run(
        [
            'rpmbuild',
            '-ba',
            *target,
            '--define',
            '_topdir ' + str(top),
            str(top / 'SPECS/liner-notes.spec'),
        ],
        check=True,
    )


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument(
        '--suse-i586',
        action='store_true',
        help='Use the openSUSE recipe on a native 32-bit x86 userspace',
    )
    p.add_argument('output', type=Path)
    a = p.parse_args()
    top = _new_buildroot(a.output)
    if a.suse_i586:
        release = platform.freedesktop_os_release()
        if struct.calcsize('P') != 4 or release.get('ID') != 'opensuse-tumbleweed':
            p.error('openSUSE Tumbleweed with a native 32-bit userspace is required')
    recipe = 'liner-notes-suse.spec' if a.suse_i586 else 'liner-notes.spec'
    spec = (ROOT / 'linux/rpm' / recipe).read_text(encoding='utf8')
    version = next(line.split()[1] for line in spec.splitlines() if line.startswith('Version:'))
    stem = 'liner-notes-' + version
    _write_source_archive(top, stem)
    (top / 'SPECS/liner-notes.spec').write_text(spec, encoding='utf8')
    _build_rpms(top, a.suse_i586)


if __name__ == '__main__':
    main()
