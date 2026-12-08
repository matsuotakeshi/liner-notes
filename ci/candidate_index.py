"""Assemble a provenance-only candidate index; not a release or deployment set.

This module is a draft. It performs no artifact retrieval, environment
measurement or package acceptance. Its output is not a deployable receipt.
"""
from reuse_checks import verify_api_candidate


def assemble_index(repo, evaluated_sha, profile, entries, required_platforms,
                   environment_fingerprints, repository_id, workflow_ids, artifact_names):
    expected = set(required_platforms)
    if not expected or len(expected) != len(required_platforms):
        raise ValueError('Invalid required platform list')
    if (not isinstance(entries, dict) or set(entries) != expected
            or set(environment_fingerprints) != expected or set(workflow_ids) != expected
            or set(artifact_names) != expected):
        raise ValueError('Missing or unexpected platform candidate')
    results = {}
    for platform in sorted(expected):
        entry = entries[platform]
        if not isinstance(entry, dict) or set(entry) != {'run', 'artifact', 'archive'}:
            raise ValueError('Invalid platform candidate')
        results[platform] = verify_api_candidate(
            repo, evaluated_sha, platform, profile, entry['run'], entry['artifact'],
            entry['archive'], environment_fingerprints[platform], repository_id,
            workflow_ids[platform], artifact_names[platform])
    return {'schema': 1, 'kind': 'provenance-only', 'profile': profile,
            'evaluation_sha': evaluated_sha, 'platforms': results}
