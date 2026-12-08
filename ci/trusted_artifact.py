"""Check GitHub API metadata and read a small receipt from a verified ZIP.

No network access or automatic reuse is performed here. Callers must obtain
metadata directly from the authenticated GitHub API and pin their allowed
repository, workflow and artifact name. Package extraction and environment
attestation remain separate requirements.
"""
import hashlib
import json
from pathlib import Path
import re
import stat
import zipfile

SHA1 = re.compile(r'[0-9a-f]{40}\Z')
DIGEST = re.compile(r'sha256:([0-9a-f]{64})\Z')


def verified_metadata(run, artifact, repository_id, workflow_id, artifact_name):
    if type(repository_id) is not int or type(workflow_id) is not int or not artifact_name:
        raise ValueError('Expected trusted repository and workflow identities')
    if not isinstance(run, dict) or not isinstance(artifact, dict):
        raise ValueError('Missing API metadata')
    source = run.get('head_sha')
    if (type(run.get('id')) is not int or type(run.get('run_attempt')) is not int
            or run['run_attempt'] < 1 or run.get('workflow_id') != workflow_id
            or run.get('repository', {}).get('id') != repository_id
            or run.get('head_repository', {}).get('id') != repository_id
            or run.get('head_branch') != 'main' or run.get('event') not in ('push', 'workflow_dispatch')
            or run.get('status') != 'completed' or run.get('conclusion') != 'success'
            or not isinstance(source, str) or not SHA1.fullmatch(source)):
        raise ValueError('Untrusted workflow run')
    linked = artifact.get('workflow_run')
    digest = artifact.get('digest')
    match = DIGEST.fullmatch(digest) if isinstance(digest, str) else None
    if (type(artifact.get('id')) is not int or artifact.get('name') != artifact_name
            or artifact.get('expired') is not False or not match or not isinstance(linked, dict)
            or linked.get('id') != run['id'] or linked.get('repository_id') != repository_id
            or linked.get('head_repository_id') != repository_id or linked.get('head_branch') != 'main'
            or linked.get('head_sha') != source):
        raise ValueError('Untrusted workflow artifact')
    return ({'id': run['id'], 'run_attempt': run['run_attempt'], 'head_sha': source,
             'head_branch': 'main', 'event': run['event'], 'conclusion': 'success',
             'workflow': workflow_id},
            {'id': artifact['id'], 'run_id': run['id'], 'name': artifact_name, 'sha256': match.group(1)})


def read_verified_receipt(archive, expected_sha256):
    archive = Path(archive)
    if (not isinstance(expected_sha256, str) or not re.fullmatch('[0-9a-f]{64}', expected_sha256)
            or archive.is_symlink() or not archive.is_file()):
        raise ValueError('Unsafe artifact archive')
    digest = hashlib.sha256()
    with archive.open('rb') as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(chunk)
    if digest.hexdigest() != expected_sha256:
        raise ValueError('Artifact digest mismatch')
    try:
        with zipfile.ZipFile(archive) as bundle:
            entries = [info for info in bundle.infolist() if info.filename == 'PROVENANCE.json']
            if len(entries) != 1:
                raise ValueError('Missing or duplicate provenance receipt')
            info = entries[0]
            mode = (info.external_attr >> 16) & 0o170000
            if info.is_dir() or mode not in (0, stat.S_IFREG) or info.file_size > 65536:
                raise ValueError('Unsafe provenance receipt')
            record = json.loads(bundle.read(info).decode('utf8'))
    except (zipfile.BadZipFile, UnicodeError, json.JSONDecodeError) as exc:
        raise ValueError('Malformed provenance receipt') from exc
    if not isinstance(record, dict):
        raise ValueError('Invalid provenance receipt')
    return record
