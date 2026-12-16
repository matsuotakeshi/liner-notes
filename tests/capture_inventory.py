"""Bind captures from the isolated UI tests to the actual checked-out source."""

import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import subprocess

PROFILES = (
    'rtbbs',
    'mmm',
    'mash',
    'ktbbs',
    'big-model',
    'wani-bbs',
    'net-cock',
    'vs',
    'wwiv',
    'erika-k',
)


def inventory(kind, root):
    rows = []
    for language in ('ja', 'en'):
        if kind == 'web':
            for screen, role in [
                ('home', 'admin'),
                ('article', 'admin'),
                ('register', 'guest'),
                ('pending', 'applicant'),
            ]:
                rows.append(
                    dict(
                        file=f'{screen}-{language}.png',
                        ui='web',
                        screen=screen,
                        language=language,
                        role=role,
                    )
                )
        else:
            for ui in PROFILES:
                for mode, role in [('open', 'member'), ('approval', 'applicant')]:
                    rows.append(
                        dict(
                            file=f'registration/{ui}-{language}-{mode}.txt',
                            ui=ui,
                            screen='register-' + mode,
                            language=language,
                            role=role,
                        )
                    )
                for width in (40, 60, 80, 120):
                    screen = 'bbs' if ui == 'wwiv' else 'main'
                    stem = f'{ui}-{language}-{width}x{40 if width == 120 else 24}.raw'
                    if ui in ('wwiv', 'erika-k'):
                        stem = f'{ui}/{ui}-{screen}-{language}-{width}x24.txt'
                    rows.append(
                        dict(
                            file=stem,
                            ui=ui,
                            screen=screen,
                            language=language,
                            role='member',
                            columns=width,
                            rows=40 if width == 120 and ui not in ('wwiv', 'erika-k') else 24,
                        )
                    )
    for row in rows:
        data = (root / row['file']).read_bytes()
        if not data or (kind == 'web' and not data.startswith(b'\x89PNG\r\n\x1a\n')):
            raise ValueError(f'Invalid capture: {row["file"]}')
        row['sha256'] = hashlib.sha256(data).hexdigest()
    return rows


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('kind', choices=('terminal', 'web'))
    parser.add_argument('path', type=Path)
    args = parser.parse_args()
    rows = inventory(args.kind, args.path)
    header = Path(__file__).resolve().parents[1] / 'src/session_io.h'
    version = re.search(
        r'^#define LINER_VERSION_TEXT "([^"]+)"', header.read_text(encoding='utf8'), re.M
    )
    if not version:
        raise ValueError('Missing runtime version')
    doc = dict(
        runtime_version=version.group(1),
        source_sha=subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip(),
        run_id=os.getenv('GITHUB_RUN_ID'),
        attempt=os.getenv('GITHUB_RUN_ATTEMPT'),
        screens=rows,
    )
    (args.path / 'capture-inventory.json').write_text(
        json.dumps(doc, indent=2) + '\n', encoding='utf8'
    )
    print(f'PASS {len(rows)} {args.kind} captures at {doc["source_sha"]}')
