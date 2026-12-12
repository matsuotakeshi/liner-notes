"""Bind captures from the isolated UI tests to the actual checked-out source."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

PROFILES = ('rtbbs', 'mmm', 'mash', 'ktbbs', 'big-model', 'wani-bbs', 'net-cock', 'vs',
            'wwiv', 'erika-k')


def inventory(kind, root):
    rows = []
    for language in ('ja', 'en'):
        if kind == 'web':
            for screen in ('home', 'article'):
                rows.append(dict(file=f'{screen}-{language}.png', ui='web', screen=screen,
                                 language=language, role='admin'))
        else:
            for ui in PROFILES:
                for width in (40, 60, 80, 120):
                    screen = 'bbs' if ui == 'wwiv' else 'main'
                    stem = f'{ui}-{language}-{width}x{40 if width == 120 else 24}.raw'
                    if ui in ('wwiv', 'erika-k'):
                        stem = f'{ui}/{ui}-{screen}-{language}-{width}x24.txt'
                    rows.append(dict(file=stem, ui=ui, screen=screen, language=language, role='member'))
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
    doc = dict(source_sha=subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip(),
               run_id=os.getenv('GITHUB_RUN_ID'), attempt=os.getenv('GITHUB_RUN_ATTEMPT'),
               screens=rows)
    (args.path / 'capture-inventory.json').write_text(json.dumps(doc, indent=2)+'\n', encoding='utf8')
    print(f'PASS {len(rows)} {args.kind} captures at {doc["source_sha"]}')
