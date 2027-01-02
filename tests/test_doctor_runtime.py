"""Diagnose both current runtime SQLite formats without modifying their files."""

import argparse
import hashlib
import json
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from connection_fixture import stop_peer

ROOT = Path(__file__).resolve().parents[1]


def wait_for_listener(process, log):
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline:
        if b'LISTEN ' in log.read_bytes():
            break
        if process.poll() is not None:
            raise AssertionError(log.read_text(errors='replace'))
        time.sleep(0.05)
    else:
        raise AssertionError('runtime startup timeout')


def create_database(runtime, option, stage):
    data = stage / 'var/lib/liner-notes'
    data.mkdir(parents=True)
    database = data / 'liner.sqlite'
    log = stage / 'startup.log'
    with log.open('wb') as output:
        process = subprocess.Popen(
            [str(runtime), option, str(database), '0'],
            cwd=data,
            stdout=output,
            stderr=subprocess.STDOUT,
        )
        try:
            wait_for_listener(process, log)
        finally:
            stop_peer(process, terminate_first=True, initial_timeout=15)


def state(stage):
    return {
        str(p.relative_to(stage)): (
            hashlib.sha256(p.read_bytes()).hexdigest(),
            p.stat().st_mode,
            p.stat().st_mtime_ns,
        )
        for p in stage.rglob('*')
        if p.is_file()
    }


def check_diagnosis(doctor_command, option, stage):
    config = stage / 'etc/liner-notes/liner-notes.env'
    config.parent.mkdir(parents=True)
    config.write_text(
        'LINER_NOTES_OPTIONS="' + option + ' /var/lib/liner-notes/liner.sqlite 2222"\n',
        encoding='utf-8',
    )

    before = state(stage)
    result = subprocess.run(
        [
            *doctor_command,
            '--root',
            str(stage),
            '--os',
            'Linux',
            '--check-database',
            '--json',
            '--lang',
            'en',
        ],
        capture_output=True,
        text=True,
        timeout=60,
    )
    assert result.returncode == 0, (result.stdout, result.stderr)
    assert json.loads(result.stdout)['read_only']
    assert before == state(stage), 'diagnosis changed runtime data/configuration'
    print('PASS doctor against runtime ' + option + '; content/metadata/file inventory unchanged')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runtime', nargs='?', type=Path, default=Path('./runtime'))
    parser.add_argument(
        '--doctor', type=Path, help='Installed doctor executable; defaults to the source script'
    )
    args = parser.parse_args()
    runtime = args.runtime.resolve(strict=True)
    doctor_command = (
        [str(args.doctor.resolve(strict=True))]
        if args.doctor
        else [sys.executable, '-B', str(ROOT / 'scripts/doctor.py')]
    )

    with tempfile.TemporaryDirectory(prefix='doctor-runtime-') as temporary:
        root = Path(temporary)
        for option in ('--database', '--database-structured'):
            stage = root / option[2:]
            create_database(runtime, option, stage)
            check_diagnosis(doctor_command, option, stage)


if __name__ == '__main__':
    main()
