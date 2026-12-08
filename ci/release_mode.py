#!/usr/bin/env python3
"""Select native fleet scope from a trusted main push or an explicit manual run."""
import json
import os
from pathlib import Path
import re
import subprocess

VERSION_FILE = 'docs/manual/manifest.json'
SHA = re.compile(r'[0-9a-f]{40}\Z')
VERSION = re.compile(r'[0-9]+(?:\.[0-9]+)+(?:[-+][0-9A-Za-z.-]+)?\Z')


def version_at(repo, sha):
    if not isinstance(sha, str) or not SHA.fullmatch(sha) or sha == '0' * 40:
        raise ValueError('Missing trusted comparison commit')
    try:
        raw = subprocess.check_output(['git', '-C', str(Path(repo)), 'show', f'{sha}:{VERSION_FILE}'],
                                      stderr=subprocess.PIPE)
        value = json.loads(raw.decode('utf-8'))['version']
    except (subprocess.CalledProcessError, UnicodeError, json.JSONDecodeError, KeyError, TypeError) as exc:
        raise ValueError('Cannot read version from commit') from exc
    if not isinstance(value, str) or not VERSION.fullmatch(value):
        raise ValueError('Invalid release version')
    return value


def profile_for(repo, event, payload, head, requested=None):
    if event == 'workflow_dispatch':
        if requested not in ('merge', 'release'):
            raise ValueError('Manual profile is required')
        return requested
    if event != 'push' or not isinstance(payload, dict) or payload.get('after') != head:
        raise ValueError('Expected a matching main push')
    return 'release' if version_at(repo, payload.get('before')) != version_at(repo, head) else 'merge'


def main():
    from native_receipts import matrix_for
    event = os.environ['GITHUB_EVENT_NAME']
    payload = json.loads(Path(os.environ['GITHUB_EVENT_PATH']).read_text(encoding='utf8'))
    head = os.environ['GITHUB_SHA']
    checkout = subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip()
    if os.environ.get('GITHUB_REF') != 'refs/heads/main' or head != checkout:
        raise ValueError('Expected exact trusted main checkout')
    profile = profile_for(Path.cwd(), event, payload, head, os.environ.get('INPUT_PROFILE'))
    with Path(os.environ['GITHUB_OUTPUT']).open('a', encoding='utf8') as out:
        out.write('profile=' + profile + '\n')
        out.write('matrix=' + json.dumps(matrix_for(profile), separators=(',', ':')) + '\n')


if __name__ == '__main__':
    main()
