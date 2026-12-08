"""Fail-closed checks for a reuse candidate; not yet wired to CI.

The caller must obtain `run` and `artifact` from the GitHub API for the
repository's allowed workflow, verify archive membership safely, and calculate
complete current environment inputs. Source equality alone is insufficient.
"""
import hashlib
from pathlib import Path
import re
import subprocess

from source_fingerprint import source_fingerprint

SHA1 = re.compile(r'[0-9a-f]{40}\Z')
SHA256 = re.compile(r'[0-9a-f]{64}\Z')


def is_ancestor(repo, old, new):
    result = subprocess.run(['git', '-C', str(repo), 'merge-base', '--is-ancestor', old, new],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if result.returncode not in (0, 1):
        raise ValueError('Commit ancestry cannot be verified')
    return result.returncode == 0


def verify_reuse(repo, evaluated_sha, platform, profile, candidate, run, artifact,
                 archive_path, current_environment_sha256, allowed_workflow):
    """Check independently supplied GitHub metadata, archive and inputs.

    `candidate` must be read from the verified archive, not from a mutable
    checkout. This check is one layer, not a complete reuse authorization.
    """
    if profile not in ('merge', 'release') or not SHA1.fullmatch(evaluated_sha or ''):
        raise ValueError('Invalid evaluation context')
    if not isinstance(candidate, dict) or candidate.get('schema') != 1 or candidate.get('platform') != platform:
        raise ValueError('Invalid candidate identity')
    original = candidate.get('source_sha')
    if not isinstance(original, str) or not SHA1.fullmatch(original):
        raise ValueError('Invalid original source')
    if profile == 'release' and original != evaluated_sha:
        raise ValueError('Numbered release requires the exact source commit')
    if not is_ancestor(repo, original, evaluated_sha):
        raise ValueError('Original source is not an ancestor')
    if (not isinstance(run, dict) or run.get('id') != candidate.get('run_id')
            or run.get('run_attempt') != candidate.get('run_attempt')
            or run.get('head_sha') != original or run.get('head_branch') != 'main'
            or run.get('event') not in ('push', 'workflow_dispatch')
            or run.get('conclusion') != 'success' or run.get('workflow') != allowed_workflow):
        raise ValueError('Untrusted or mismatched originating run')
    if (candidate.get('test_status') != 'passed' or candidate.get('commit_agnostic') is not True
            or candidate.get('input_schema') != 'full-git-tree-v1'):
        raise ValueError('Missing required input or test attestation')
    if not isinstance(current_environment_sha256, str) or not SHA256.fullmatch(current_environment_sha256):
        raise ValueError('Missing complete environment fingerprint')
    if candidate.get('environment_sha256') != current_environment_sha256:
        raise ValueError('Build and test environment changed')
    current_source = source_fingerprint(repo, evaluated_sha)
    original_source = source_fingerprint(repo, original)
    if candidate.get('source_sha256') != original_source or original_source != current_source:
        raise ValueError('Tracked source inputs changed')
    if (not isinstance(artifact, dict) or artifact.get('run_id') != run['id']
            or artifact.get('name') != candidate.get('artifact_name')):
        raise ValueError('Artifact identity mismatch')
    expected = artifact.get('sha256')
    if not isinstance(expected, str) or not SHA256.fullmatch(expected):
        raise ValueError('Missing independent artifact digest')
    archive = Path(archive_path)
    if not archive.is_file() or archive.is_symlink():
        raise ValueError('Artifact archive is unavailable')
    digest = hashlib.sha256()
    with archive.open('rb') as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(chunk)
    if digest.hexdigest() != expected:
        raise ValueError('Artifact digest mismatch')
    return {'platform': platform, 'evaluation_sha': evaluated_sha, 'source_sha': original,
            'run_id': run['id'], 'run_attempt': run['run_attempt'], 'artifact_sha256': expected,
            'disposition': 'same-commit' if original == evaluated_sha else 'reused'}


def verify_api_candidate(repo, evaluated_sha, platform, profile, raw_run, raw_artifact,
                         archive_path, current_environment_sha256, repository_id,
                         workflow_id, artifact_name):
    """Combine independent API metadata, verified ZIP receipt and reuse checks."""
    from trusted_artifact import read_verified_receipt, verified_metadata
    run, artifact = verified_metadata(raw_run, raw_artifact, repository_id, workflow_id, artifact_name)
    candidate = read_verified_receipt(archive_path, artifact['sha256'])
    return verify_reuse(repo, evaluated_sha, platform, profile, candidate, run, artifact,
                        archive_path, current_environment_sha256, workflow_id)
