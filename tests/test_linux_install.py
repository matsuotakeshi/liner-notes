"""Staged Linux installation preserves local assets and rejects symlinks."""

from pathlib import Path
import importlib.util
import os
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('install_linux', ROOT / 'scripts/install-linux.py')
installer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(installer)
with tempfile.TemporaryDirectory(prefix='install-linux-') as tmp:
    base = Path(tmp)
    stage = base / 'stage'
    installer.install(str(stage), '/usr/local', sys.executable)
    assets = [
        stage / 'etc/liner-notes/liner-notes.env',
        stage / 'usr/local/share/liner-notes/banner.txt',
        stage / 'usr/local/share/liner-notes/help/ja/read.txt',
        stage / 'usr/local/lib/systemd/system/liner-notes.service',
    ]
    for p in assets:
        p.write_text('local customization\n')
    display = stage / 'usr/local/share/liner-notes/display'
    local = stage / 'etc/liner-notes/display-local/ui/rtbbs/en/menus/main.txt'
    assert not local.parent.exists()
    local.parent.mkdir(parents=True)
    local.write_bytes(b'operator display\n')
    (display / 'ui/rtbbs/en/menus/main.txt').write_bytes(b'old package display\n')
    installer.install(str(stage), '/usr/local', sys.executable)
    assert local.read_bytes() == b'operator display\n'
    source = ROOT / 'resources/default'
    assert {p.relative_to(display) for p in display.rglob('*.txt')} == {
        p.relative_to(source) for p in source.rglob('*.txt')
    }
    for p in display.rglob('*.txt'):
        assert p.read_bytes() == (source / p.relative_to(display)).read_bytes()
        assert p.stat().st_mode & 0o777 == 0o644
    assert (
        '--display-dir /usr/local/share/liner-notes/display'
        in assets[0].with_suffix('.env.sample').read_text()
    )
    assert '--display-dir' not in assets[0].read_text()
    subprocess.run(
        [
            stage / 'usr/local/sbin/liner-notes',
            '--check-display-resources',
            '--display-dir',
            display,
            '--display-local-dir',
            stage / 'etc/liner-notes/display-local',
        ],
        check=True,
        capture_output=True,
        timeout=10,
    )
    for p in assets:
        assert p.read_text() == 'local customization\n'
        assert p.with_name(p.name + '.sample').read_text() != 'local customization\n'
    unchanged = stage / 'usr/local/share/liner-notes/help/ja/content.txt'
    unchanged.write_bytes(b'previous default\n')
    unchanged.with_name(unchanged.name + '.sample').write_bytes(b'previous default\n')
    installer.install(str(stage), '/usr/local', sys.executable)
    assert unchanged.read_bytes() == (ROOT / 'help/ja/content.txt').read_bytes()
    assert assets[2].read_text() == 'local customization\n'
    docs = stage / 'usr/local/share/doc/liner-notes'
    assert (docs / 'manual/boards.md').read_bytes() == (ROOT / 'docs/manual/boards.md').read_bytes()
    assert (docs / 'index.html').is_file() or (docs / 'index.md').is_file()
    assert not list(docs.glob('STAGE*.md')) and not (docs / 'development').exists()
    for name in ('liner-notes-door-broker.service', 'liner-notes-door-isolation.service'):
        unit = stage / 'usr/local/share/liner-notes/door-services' / name
        assert unit.is_file() and '@PYTHON@' not in unit.read_text()
        assert not (stage / 'usr/local/lib/systemd/system' / name).exists(), (
            'Candidate must not activate automatically'
        )
    assert not (stage / 'var').exists(), 'Installer must not create or alter instance data'
    for role in ('broker', 'isolation'):
        entry = stage / 'usr/local/libexec/liner-notes' / ('door-' + role)
        assert entry.stat().st_mode & 0o777 == 0o755
        assert '@PREFIX@' not in entry.read_text() and '@PYTHON@' not in entry.read_text()
        assert f'door_{role}.py "$@"' in entry.read_text()
        subprocess.run(['sh', '-n', entry], check=True)
    assert (stage / 'usr/local/sbin/liner-notes').read_bytes() == (ROOT / 'runtime').read_bytes()
    helper = stage / 'usr/local/libexec/liner-notes-door-lock'
    assert helper.read_bytes() == (ROOT / 'liner-notes-door-lock').read_bytes()
    assert helper.stat().st_mode & 0o777 == 0o755
    assert os.access(stage / 'usr/local/share/liner-notes/scripts/door_guess.py', os.X_OK)
    assert os.access(stage / 'usr/local/share/liner-notes/scripts/door_clans.sh', os.X_OK)
    wrapper = stage / 'usr/local/bin/liner-notes-doctor'
    assert wrapper.is_file() and '--prefix /usr/local' in wrapper.read_text()
    assert (stage / 'usr/local/share/liner-notes/scripts/doctor.py').read_bytes() == (
        ROOT / 'scripts/doctor.py'
    ).read_bytes()
    for name in ('normalized_fields.py', 'structured_db.py', 'database_tools.py'):
        assert (stage / 'usr/local/share/liner-notes/scripts' / name).read_bytes() == (
            ROOT / 'scripts' / name
        ).read_bytes()
    assert not (stage / 'usr/local/bin/liner-notes-ssh').exists(), (
        'FreeBSD-specific Telnet wrapper must not be installed on Linux'
    )
    for p in (stage / 'usr/local/bin').glob('*'):
        assert os.access(p, os.X_OK), p
        if p.read_bytes().startswith(b'#!/bin/sh'):
            subprocess.run(['sh', '-n', p], check=True)
    unsafe = base / 'unsafe'
    unsafe.mkdir()
    (unsafe / 'usr').symlink_to(base, target_is_directory=True)
    try:
        installer.install(str(unsafe), '/usr/local', sys.executable)
    except ValueError:
        pass
    else:
        raise AssertionError('Symlink destination accepted')
print(
    'PASS Linux staged install, repeat updates preserve config/help/banner/unit, no data mutation, wrapper syntax, symlink rejection'
)
