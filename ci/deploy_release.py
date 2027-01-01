#!/usr/bin/env python3
"""Fresh GitHub admission plus ordered production transport; plan is default.

This workflow controller is not a root helper. It cannot authorize a deployment
using user-supplied JSON evidence; it fetches GitHub evidence itself each time.
"""

import argparse
import datetime
import io
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from deploy_policy import (
    SCOPES,
    PLATFORMS,
    approval_phrase,
    authorization,
    canonical,
    digest_file,
    require,
    sign,
    transaction_id,
    validate_environment,
    validate_release,
    verify,
)
from deploy_transaction import rollout
from release_admission import latest_successful_run, verify_receipt

REPO = 'matsuotakeshi/liner-notes'
GATES = {
    'native': (
        'multi-os-ci.yml',
        'push',
        'Run native suites through existing CI SSH accounts',
        'native-ci-results',
    ),
    'linux': ('linux.yml', 'push', 'Build and test in the target distribution', None),
    'freebsd': (
        'freebsd-package.yml',
        'push',
        'Build and inspect pkg on FreeBSD CI host',
        'liner-notes-freebsd15-packages',
    ),
    'rocky': (
        'rocky-package.yml',
        'push',
        'Build 3 RPMs inside disposable Rocky Linux 10',
        'liner-notes-rocky10-packages',
    ),
    'debian': (
        'debian-package.yml',
        'push',
        'Build and test in isolated Debian 13',
        'liner-notes-debian13-packages',
    ),
    'release_set': (
        'release-set.yml',
        'workflow_run',
        'Save verified release-set receipt (no packages are deployed)',
        'liner-notes-release-set-receipt',
    ),
    'manual': ('manual.yml', 'push', None, 'canonical-manual'),
    'connectivity': (
        'production-ssh-smoke.yml',
        'workflow_dispatch',
        'Verify production SSH access',
        None,
    ),
    'deployment': (
        'deployment-safety.yml',
        'push',
        'Test closed deployment policy and isolated three-node transactions',
        None,
    ),
    'freebsd_upgrade': (
        'freebsd-upgrade-acceptance.yml',
        'workflow_run',
        'Verify full package upgrade in a disposable VNET jail',
        'liner-notes-freebsd-upgrade',
    ),
    'solaris': (
        'solaris-build-test.yml',
        'schedule',
        'Build and test exact main using the existing Solaris CI account',
        'native-ci-solaris-results',
    ),
    'selinux': (
        'selinux.yml',
        'push',
        'Acquire Rocky and run the exact-main Enforcing acceptance',
        'selinux-native-acceptance',
    ),
    'doctor': (
        'doctor.yml',
        'push',
        'Read-only, malformed configuration, WAL and policy tests',
        'doctor-evidence',
    ),
}


def api(path, binary=False):
    require(path.startswith('repos/' + REPO + '/'), 'Unexpected GitHub API scope')
    result = subprocess.run(
        ['gh', 'api', path], stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False
    )
    require(result.returncode == 0, 'GitHub evidence unavailable')
    return result.stdout if binary else json.loads(result.stdout)


def artifact_blob(artifact, basename, optional=False):
    data = api(f'repos/{REPO}/actions/artifacts/{artifact["id"]}/zip', binary=True)
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        entries = [i for i in archive.infolist() if Path(i.filename).name == basename]
        if optional and not entries:
            return None
        require(
            len(entries) == 1 and entries[0].file_size <= 8 * 1024 * 1024,
            'Missing/ambiguous artifact evidence',
        )
        return archive.read(entries[0])


def artifact_json(artifact, basename, optional=False):
    content = artifact_blob(artifact, basename, optional)
    return json.loads(content) if content is not None else None


def successful_execution(jobs, step, minimum=1, *, previous_names=()):
    require(
        isinstance(jobs.get('jobs'), list) and jobs.get('total_count', 0) <= 100,
        'Incomplete CI job evidence',
    )
    if step is None:
        require(
            jobs['jobs'] and all(j.get('conclusion') == 'success' for j in jobs['jobs']),
            'Required CI was skipped/failed',
        )
        return
    accepted_names = (step, *previous_names)
    executed = [
        j
        for j in jobs['jobs']
        if any(
            s.get('name') in accepted_names and s.get('conclusion') == 'success'
            for s in j.get('steps', [])
        )
    ]
    require(
        len(executed) >= minimum and all(j.get('conclusion') == 'success' for j in executed),
        'Required tests were not actually executed',
    )


def fresh_connectivity(jobs, now=None, step='Verify production SSH access'):
    now = now or datetime.datetime.now(datetime.timezone.utc)
    steps = [
        s
        for j in jobs.get('jobs', [])
        if j.get('conclusion') == 'success'
        for s in j.get('steps', [])
        if s.get('name') == step and s.get('conclusion') == 'success'
    ]
    require(len(steps) == 1, 'Current production preflight step is missing or ambiguous')
    completed = datetime.datetime.fromisoformat(steps[0]['completed_at'].replace('Z', '+00:00'))
    require(
        completed.tzinfo is not None and 0 <= (now - completed).total_seconds() <= 3600,
        'Production connectivity check must have completed within the last hour',
    )


def connectivity_runs(document, scope):
    """Keep success and failure evidence separate for each dispatch scope."""
    require(
        scope in SCOPES
        and document.get('total_count', 0) <= 100
        and isinstance(document.get('workflow_runs'), list),
        'Incomplete connectivity run evidence',
    )
    title = f'Production SSH connectivity ({scope})'
    return {
        'workflow_runs': [
            run for run in document['workflow_runs'] if run.get('display_title') == title
        ]
    }


def latest_full_run(document, sha, event, label):
    """Allow an explicit full manual run after a documentation-only push.

    Run/job/artifact provenance checks still apply; manual is not a substitute
    for executing the required build/test steps on this exact main revision.
    """
    events = {event, 'workflow_dispatch'}
    if label == 'solaris' and event == 'schedule':
        # Retain exact-SHA evidence created before Solaris switched to daily CI.
        events.add('push')
    candidates = [
        r
        for r in document.get('workflow_runs', [])
        if r.get('head_sha') == sha and r.get('head_branch') == 'main' and r.get('event') in events
    ]
    require(candidates, 'No exact-main automatic/manual CI run')
    latest = max(
        candidates, key=lambda r: (r.get('run_number', 0), r.get('run_attempt', 0), r.get('id', 0))
    )
    return latest_successful_run(document, sha, latest['event'], label)


def trusted_release_ancestor(release_sha, controller_sha):
    """A later reviewed controller may deploy an older, still verified release."""
    require(
        api(f'repos/{REPO}/git/ref/heads/main')['object']['sha'] == controller_sha,
        'Main moved after controller dispatch; dispatch again and obtain fresh approval',
    )
    if release_sha != controller_sha:
        comparison = api(f'repos/{REPO}/compare/{release_sha}...{controller_sha}')
        require(
            comparison.get('status') == 'ahead'
            and comparison.get('base_commit', {}).get('sha') == release_sha
            and comparison.get('merge_base_commit', {}).get('sha') == release_sha,
            'Release is not an ancestor of the reviewed main controller',
        )


def read_published_release(published, folder):
    require(
        published.get('draft') is False and published.get('prerelease') is False,
        'An approved published stable release is required',
    )
    manifests = [
        asset for asset in published['assets'] if asset['name'] == 'DEPLOYMENT-MANIFEST.json'
    ]
    require(len(manifests) == 1, 'Release lacks a signed deployment manifest')
    subprocess.run(
        [
            'gh',
            'release',
            'download',
            published['tag_name'],
            '--repo',
            REPO,
            '--pattern',
            'DEPLOYMENT-MANIFEST.json',
            '--dir',
            str(folder),
        ],
        check=True,
    )
    envelope = json.loads((folder / 'DEPLOYMENT-MANIFEST.json').read_text())
    release = validate_release(verify(envelope, os.environ['LN_RELEASE_PUBLIC_KEY'].encode()))
    require(
        release['release_id'] == published['id'] and release['tag'] == published['tag_name'],
        'Release identity mismatch',
    )
    return envelope, release


def resolve_published_source(tag, controller_sha):
    require(re.fullmatch(r'v[0-9]+(?:\.[0-9]+){1,3}', tag), 'Stable release tag required')
    published = api(f'repos/{REPO}/releases/tags/{tag}')
    require(published.get('tag_name') == tag, 'Release tag mismatch')
    with tempfile.TemporaryDirectory(prefix='liner-solaris-release-') as temporary:
        _, release = read_published_release(published, Path(temporary))
    source = release['source_sha']
    require(
        api(f'repos/{REPO}/commits/{tag}')['sha'] == source, 'Release tag points to another commit'
    )
    trusted_release_ancestor(source, controller_sha)
    return source


def matching_artifacts(document, name, run_id, sha):
    require(document.get('total_count', 0) <= 100, 'Incomplete artifact evidence')
    matches = [
        a
        for a in document.get('artifacts', [])
        if a.get('name') == name
        and a.get('expired') is False
        and a.get('workflow_run', {}).get('head_sha') == sha
        and a.get('workflow_run', {}).get('id') == run_id
    ]
    return matches


def select_artifact(document, name, run_id, sha):
    matches = matching_artifacts(document, name, run_id, sha)
    require(len(matches) == 1, 'Required CI artifact is absent, expired or ambiguous')
    return matches[0]


def matrix_solaris_artifact(jobs, artifacts, run_id, sha):
    """Require the Solaris job and receipt when this is a per-OS matrix run."""
    solaris_jobs = [job for job in jobs['jobs'] if job.get('name') == 'Native regression / solaris']
    if not solaris_jobs and not any(
        a.get('name', '').startswith('native-ci-os-') for a in artifacts.get('artifacts', [])
    ):
        return None  # Historical native runs used a separate Solaris workflow.
    require(len(solaris_jobs) == 1, 'Solaris matrix job is missing or ambiguous')
    successful_execution({'jobs': solaris_jobs}, GATES['native'][2])
    return select_artifact(artifacts, 'native-ci-os-solaris', run_id, sha)


def policy_source_run(artifact, sha, runs, event):
    sources = artifact_blob(artifact, 'RELEASE-SOURCES.txt').decode('utf-8')
    rows = [
        line.split() for line in sources.splitlines() if line.split()[:1] == ['rocky10-selinux']
    ]
    require(
        len(rows) == 1 and len(rows[0]) == 3 and rows[0][1] == sha,
        'Release set has no unambiguous exact-SHA SELinux source run',
    )
    match = re.fullmatch(r'https://github.com/' + REPO + r'/actions/runs/([1-9][0-9]*)', rows[0][2])
    require(match is not None, 'Invalid SELinux policy source run URL')
    run_id = int(match[1])
    return latest_full_run(
        {'workflow_runs': [r for r in runs['workflow_runs'] if r['id'] == run_id]},
        sha,
        event,
        'selinux',
    )


def selinux_receipt(document, name, run_id, sha):
    # Failed attempts can leave a diagnostic ZIP with the same name.
    receipts = [
        artifact_json(a, 'SELINUX-ACCEPTANCE.json', optional=True)
        for a in matching_artifacts(document, name, run_id, sha)
    ]
    receipts = [receipt for receipt in receipts if receipt is not None]
    require(
        len(receipts) == 1
        and receipts[0].get('source_sha') == sha
        and receipts[0].get('enforcing') is True
        and receipts[0].get('acceptance') == 'success',
        'Dedicated-domain Enforcing acceptance evidence is missing or ambiguous',
    )


def package_evidence(release, receipt, manifests, policy_manifest=None):
    """Bind optional independent-version policy to its own CI component."""
    sha = release['source_sha']
    require(
        receipt.get('source_sha') == sha and receipt.get('version') == release['version'],
        'Release-set receipt differs',
    )
    for platform in ('freebsd15', 'rocky10', 'debian13'):
        manifest = manifests[platform]
        require(
            manifest.get('source_sha') == sha and manifest.get('platform') == platform,
            'Package provenance differs',
        )
        for name, package in release['platforms'][platform].items():
            if name == 'liner-notes-selinux':
                continue
            expected = {k: v for k, v in package.items() if k != 'version'}
            require(
                manifest.get('version') == package['version']
                and manifest['packages'].get(name) == expected,
                'Signed package differs from CI-generated package',
            )
            require(
                receipt['platforms'][platform]['version'] == package['version']
                and receipt['platforms'][platform]['packages'].get(name)
                == {'filename': package['filename'], 'sha256': package['sha256']},
                'Package is absent from verified release set',
            )
    package = release['platforms']['rocky10'].get('liner-notes-selinux')
    if package is not None:
        component = receipt.get('components', {}).get('rocky10-selinux', {})
        expected = {k: v for k, v in package.items() if k != 'version'}
        require(
            policy_manifest is not None
            and policy_manifest.get('platform') == 'rocky10-selinux'
            and policy_manifest.get('source_sha') == sha
            and policy_manifest.get('version') == package['version']
            and policy_manifest.get('packages') == {'liner-notes-selinux': expected},
            'Selected policy differs from exact-SHA policy CI',
        )
        require(
            component.get('source_sha') == sha
            and component.get('version') == package['version']
            and component.get('packages') == {'liner-notes-selinux': expected},
            'Selected policy is absent from verified release components',
        )


def _link_rehearsal(full, upgrade_run):
    """Report the tested operations of the two isolated stations, if all were verified."""
    checks = ('bidirectional', 'reply', 'withdrawal', 'restart')
    link = full.get('link_checks')
    if (
        full.get('link_installed_daemon_verified') is True
        and full.get('link_rc_verified') is True
        and isinstance(link, dict)
        and type(link.get('protocol')) is int
        and link['protocol'] == 2
        and all(link.get(key) is True for key in checks)
    ):
        return dict(
            protocol=link['protocol'],
            run_id=upgrade_run,
            tests=list(checks),
            scope='two-isolated-stations-same-package',
        )
    return None


def rehearsal_coverage(release, scope, evidence, full):
    """Report only proven fixture coverage. This never authorizes a deployment."""
    rows = {}
    for target in SCOPES[scope]:
        platform = PLATFORMS[target]
        package = release['platforms'][platform]['liner-notes']
        row = rows[target] = dict(
            platform=platform,
            version=package['version'],
            package_sha256=package['sha256'],
            previous_version=None,
            restore='unverified',
            mixed_versions='unverified',
            link=None,
            live_health='not-tested',
        )
        if platform != 'freebsd15':
            # A packaging revision smoke test is not a release rollback.
            row['package_run'] = evidence['debian' if platform == 'debian13' else 'rocky']
            continue
        row['package_run'] = evidence['freebsd']
        row['upgrade_run'] = evidence['freebsd_upgrade']
        if not evidence['freebsd_service_upgrade_verified']:
            continue
        previous = full.get('previous_version')
        if not isinstance(previous, str) or not previous.strip():
            continue
        row.update(previous_version=previous, restore='isolated-old-package-and-data')
        row['link'] = _link_rehearsal(full, row['upgrade_run'])
    return rows


def _verify_native_runs(release, artifacts, evidence, historical_solaris):
    sha = release['source_sha']
    native = artifact_json(artifacts['native'], 'results.json')
    native_results = native.get('results', [])
    native_targets = {
        'debian' if r.get('target') == 'debian13' else r.get('target') for r in native_results
    }
    require(
        native.get('ok') is True
        and native.get('source_sha') == sha
        and len(native_results) == 3
        and native_targets == {'freebsd', 'rocky', 'debian'}
        and all(r.get('source_sha') == sha and r.get('status') == 'passed' for r in native_results),
        'Native OS execution evidence is incomplete',
    )
    solaris = artifact_json(artifacts['solaris'], 'results.json')
    require(
        solaris.get('ok') is True
        and solaris.get('source_sha') == sha
        and len(solaris.get('results', [])) == 1
        and solaris['results'][0].get('target') == 'solaris'
        and solaris['results'][0].get('source_sha') == sha
        and solaris['results'][0].get('status') == 'passed',
        'Solaris native execution evidence is incomplete',
    )
    if historical_solaris is not None:
        require(
            solaris.get('controller_sha') == os.environ['GITHUB_SHA']
            and solaris.get('release_tag') == release['tag'],
            'Historical Solaris receipt differs',
        )
    if historical_solaris is not None or evidence['solaris'] == evidence['native']:
        require(
            solaris.get('suite') == 'core' and solaris['results'][0].get('suite') == 'core',
            'Solaris matrix evidence must be from the core suite',
        )


def _verify_package_manifests(release, artifacts):
    receipt = artifact_json(artifacts['release_set'], 'RELEASE-SET.json')
    manifests = {
        platform: artifact_json(artifacts[label], 'RELEASE-MANIFEST.json')
        for label, platform in (
            ('freebsd', 'freebsd15'),
            ('rocky', 'rocky10'),
            ('debian', 'debian13'),
        )
    }
    policy_manifest = (
        artifact_json(artifacts['selinux_policy'], 'RELEASE-MANIFEST.json')
        if 'selinux_policy' in artifacts
        else None
    )
    package_evidence(release, receipt, manifests, policy_manifest)


def _freebsd_upgrade_verified(release, full, historical_upgrade):
    sha = release['source_sha']
    # A resolver fixture is deliberately not a substitute for the actual
    # package/scripts/services/restore acceptance required for srv.ysni.org.
    verified = bool(
        full
        and full.get('source_sha') == sha
        and full.get('candidate_package_sha256')
        == release['platforms']['freebsd15']['liner-notes']['sha256']
        and full.get('candidate_version')
        == release['platforms']['freebsd15']['liner-notes']['version']
        and full.get('revision_only_fixture') is False
        and all(
            full.get(field) is True
            for field in (
                'full_service_update_verified',
                'backup_restore_verified',
                'config_data_retained',
                'unrelated_services_untouched',
                'old_package_restoration_verified',
            )
        )
    )
    if historical_upgrade is not None:
        verified &= (
            full.get('controller_sha') == os.environ['GITHUB_SHA']
            and full.get('release_tag') == release['tag']
        )
    return verified


def _controller_deployment_run():
    # New controller code needs its own executed safety tests, even when the
    # package is an older release. No build is dispatched from this controller.
    controller_sha = os.environ['GITHUB_SHA']
    runs = _workflow_runs('deployment-safety.yml', controller_sha)
    controller_run = latest_full_run(runs, controller_sha, 'push', 'controller_deployment')
    jobs = api(f'repos/{REPO}/actions/runs/{controller_run}/jobs?filter=latest&per_page=100')
    successful_execution(jobs, GATES['deployment'][2])
    return controller_run


def _published_release(release):
    sha = release['source_sha']
    trusted_release_ancestor(sha, os.environ['GITHUB_SHA'])
    released = api(f'repos/{REPO}/releases/{release["release_id"]}')
    require(
        released.get('tag_name') == release['tag']
        and released.get('draft') is False
        and released.get('prerelease') is False,
        'An approved published stable release is required',
    )
    commit = api(f'repos/{REPO}/commits/{release["tag"]}')
    require(commit['sha'] == sha, 'Release tag points to another commit')
    return released


def _workflow_runs(workflow, sha):
    return api(f'repos/{REPO}/actions/workflows/{workflow}/runs?head_sha={sha}&per_page=100')


def _tagged_run(workflow, controller_sha, title, label):
    runs = _workflow_runs(workflow, controller_sha)
    matches = [
        run
        for run in runs['workflow_runs']
        if run.get('display_title') == title and run.get('event') == 'workflow_dispatch'
    ]
    # Without a tagged upgrade, FreeBSD can use the original release gate.
    if not matches and label == 'freebsd_upgrade':
        return None
    return latest_full_run({'workflow_runs': matches}, controller_sha, 'workflow_dispatch', label)


def _check_gate_jobs(label, step, run_id):
    jobs = api(f'repos/{REPO}/actions/runs/{run_id}/jobs?filter=latest&per_page=100')
    # Older release commits used the original name for the same native gate.
    previous_names = (
        ('Verify the installed root-owned acceptance helper and run exact main',)
        if label == 'selinux'
        else ()
    )
    successful_execution(jobs, step, previous_names=previous_names)
    if label == 'connectivity':
        fresh_connectivity(jobs, step=step)
    if label == 'deployment':
        successful_execution(
            jobs, 'Restore and boot the actual BBS using a disposable unprivileged account'
        )
    if label == 'selinux':
        successful_execution(jobs, 'Compile the policy and its optional RPM in Rocky 10')
        successful_execution(jobs, 'Write exact-SHA Enforcing acceptance receipt')
    return jobs


def _policy_artifact(artifacts, sha, runs, event, run_id, document):
    # Keep the latest native acceptance, but verify the RPM from
    # the exact CI run identified by the signed release's receipt.
    policy_run = policy_source_run(artifacts['release_set'], sha, runs, event)
    if policy_run != run_id:
        policy_jobs = api(f'repos/{REPO}/actions/runs/{policy_run}/jobs?filter=latest&per_page=100')
        successful_execution(policy_jobs, 'Compile the policy and its optional RPM in Rocky 10')
        document = api(f'repos/{REPO}/actions/runs/{policy_run}/artifacts?per_page=100')
    return select_artifact(document, 'liner-notes-selinux-policy', policy_run, sha)


def _gate_runs(label, workflow, source_sha, scope):
    """Select the source revision and run list before evaluating success or failure."""
    if label == 'connectivity':
        # Preflight belongs to the reviewed controller and the requested hosts.
        controller_sha = os.environ['GITHUB_SHA']
        return controller_sha, connectivity_runs(_workflow_runs(workflow, controller_sha), scope)

    runs = _workflow_runs(workflow, source_sha)
    if label == 'solaris':
        # A tagged replay may share this SHA. Only the separate replay path checks its tag.
        runs['workflow_runs'] = [
            run
            for run in runs['workflow_runs']
            if not (run.get('display_title') or '').startswith('Solaris Native CI (')
        ]
    return source_sha, runs


def fresh_evidence(release, *, scope='all', connectivity=True):
    require(scope in SCOPES, 'Unknown deployment scope')
    released = _published_release(release)
    sha = release['source_sha']
    evidence, artifacts = {}, {}
    historical_upgrade = None
    historical_solaris = None
    if scope in ('all', 'freebsd'):
        historical_upgrade = _tagged_run(
            GATES['freebsd_upgrade'][0],
            os.environ['GITHUB_SHA'],
            f'FreeBSD isolated upgrade ({release["tag"]})',
            'freebsd_upgrade',
        )
    for label, (workflow, event, step, artifact_name) in GATES.items():
        if label == 'solaris' and label in artifacts:
            continue
        if label == 'connectivity':
            if not connectivity:
                continue
            if scope != 'all':
                step = f'Verify production SSH access ({scope})'
        gate_sha, runs = _gate_runs(label, workflow, sha, scope)
        if label == 'solaris' and not runs['workflow_runs']:
            gate_sha = os.environ['GITHUB_SHA']
            historical_solaris = _tagged_run(
                workflow, gate_sha, f'Solaris Native CI ({release["tag"]})', label
            )
            step = 'Build and test exact published Solaris source'
        if label == 'solaris' and historical_solaris is not None:
            run_id = historical_solaris
        elif label == 'freebsd_upgrade' and historical_upgrade is not None:
            gate_sha, run_id = os.environ['GITHUB_SHA'], historical_upgrade
        else:
            run_id = latest_full_run(runs, gate_sha, event, label)
        jobs = _check_gate_jobs(label, step, run_id)
        evidence[label] = run_id
        if artifact_name:
            document = api(f'repos/{REPO}/actions/runs/{run_id}/artifacts?per_page=100')
            if label == 'selinux':
                selinux_receipt(document, artifact_name, run_id, gate_sha)
                if 'liner-notes-selinux' in release['platforms']['rocky10']:
                    artifacts['selinux_policy'] = _policy_artifact(
                        artifacts, sha, runs, event, run_id, document
                    )
            else:
                artifacts[label] = select_artifact(document, artifact_name, run_id, gate_sha)
            if label == 'native':
                solaris_artifact = matrix_solaris_artifact(jobs, document, run_id, gate_sha)
                if solaris_artifact is not None:
                    artifacts['solaris'] = solaris_artifact
                    evidence['solaris'] = run_id
            if label == 'release_set':
                verify_receipt(document, run_id, sha)
    _verify_native_runs(release, artifacts, evidence, historical_solaris)
    _verify_package_manifests(release, artifacts)
    full = artifact_json(artifacts['freebsd_upgrade'], 'FREEBSD-SERVICE-UPGRADE.json')
    evidence['freebsd_service_upgrade_verified'] = _freebsd_upgrade_verified(
        release, full, historical_upgrade
    )
    evidence['freebsd_previous_version'] = full.get('previous_version')
    evidence['rehearsals'] = rehearsal_coverage(release, scope, evidence, full)
    evidence['controller_deployment'] = _controller_deployment_run()
    return evidence, released


def _transport_options(key):
    """Apply the same identity and pinned hosts to setup, upload, execution and cleanup."""
    return [
        '-F',
        str(ROOT / '.github/ssh/production_config'),
        '-i',
        str(key),
        '-o',
        'IdentitiesOnly=yes',
        '-o',
        'BatchMode=yes',
        '-o',
        'PasswordAuthentication=no',
        '-o',
        'KbdInteractiveAuthentication=no',
        '-o',
        'StrictHostKeyChecking=yes',
        '-o',
        'UserKnownHostsFile=' + str(ROOT / '.github/ssh/production_known_hosts'),
    ]


def _staging_commands(identity, packages):
    """Build both staging commands from the same admitted package list."""
    # Staging is unprivileged; the root helper ignores all unlisted files and
    # copies verified packages into a private root-owned transaction directory.
    staging_parent = '/var/tmp/liner-notes-deploy'
    staging = staging_parent + '/' + identity
    upload_kib = (sum(item['size'] for item in packages.values()) + 1023) // 1024
    setup = (
        f'free=$(df -Pk {staging_parent} | awk \'END {{print $4}}\') && '
        f'test "$free" -ge {upload_kib} && test ! -L {staging} && umask 077 && mkdir -p {staging}'
    )
    filenames = ' '.join(
        shlex.quote(staging + '/' + item['filename']) for item in packages.values()
    )
    cleanup = (
        f'test ! -L {staging} && '
        f'{{ test ! -d {staging} || {{ rm -f {filenames} && rmdir {staging}; }}; }}'
    )
    return staging, setup, cleanup


def _transport_report(result, target, release):
    """Reject an unrelated or inconsistent report before deciding whether to clean up."""
    report = json.loads(result.stdout)
    require(
        report.get('target') == target and report.get('source_sha') == release['source_sha'],
        'Host returned no matching deployment audit',
    )
    require(
        result.returncode == 0 or report.get('result') != 'healthy',
        'Host reported inconsistent success',
    )
    return report


def transport(target, release_envelope, authorization_envelope, folder, key):
    release = release_envelope['document']
    identity = transaction_id(release)
    options = _transport_options(key)
    host = 'ln-deploy@' + target
    packages = release['platforms'][PLATFORMS[target]]
    staging, setup, cleanup = _staging_commands(identity, packages)
    ssh = ['ssh', '-T', *options, host]

    def cleanup_upload():
        try:
            return (
                subprocess.run(
                    [*ssh, cleanup],
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    timeout=30,
                ).returncode
                == 0
            )
        except (OSError, subprocess.TimeoutExpired):
            return False

    subprocess.run([*ssh, setup], check=True, stdout=subprocess.DEVNULL)
    try:
        for item in packages.values():
            subprocess.run(
                ['scp', *options, str(folder / item['filename']), host + ':' + staging + '/'],
                check=True,
                stdout=subprocess.DEVNULL,
            )
    except Exception:
        cleanup_upload()
        raise
    result = subprocess.run(
        ['ssh', '-T', *options, host, 'sudo -n /usr/local/libexec/liner-notes-deploy-host'],
        input=canonical({'release': release_envelope, 'authorization': authorization_envelope}),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=7200,
    )
    report = _transport_report(result, target, release)
    # A matching terminal report proves the helper no longer needs the upload.
    # If transport is interrupted or ambiguous, leave the files for recovery.
    if report.get('result') in (
        'healthy',
        'preflight-failed',
        'planned-restore-required',
        'health-recheck-failed',
    ):
        if not cleanup_upload():
            report['incoming_cleanup'] = 'cleanup-pending'
    return report


def record_target(target, release, invoke, results, save):
    try:
        result = invoke()
    except Exception:
        result = {
            'target': target,
            'source_sha': release['source_sha'],
            'result': 'transport-or-admission-failed',
            'reason': 'inspect-private-host-state-before-resume',
            'finished_at': datetime.datetime.now(datetime.timezone.utc).isoformat(),
        }
    results.append(result)
    save()
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--release-id', type=int, required=True)
    parser.add_argument('--mode', choices=('plan', 'apply'), default='plan')
    parser.add_argument('--scope', choices=tuple(SCOPES), default='all')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.write_text(
        json.dumps(
            {
                'mode': args.mode,
                'release_id': args.release_id,
                'controller_sha': os.environ.get('GITHUB_SHA'),
                'targets': list(SCOPES[args.scope]),
                'run_id': os.environ.get('GITHUB_RUN_ID'),
                'run_attempt': os.environ.get('GITHUB_RUN_ATTEMPT'),
                'started_at': datetime.datetime.now(datetime.timezone.utc).isoformat(),
                'result': 'checking-admission',
            },
            indent=2,
        )
        + '\n'
    )
    try:
        execute(args)
    except Exception:
        report = json.loads(args.output.read_text())
        report.update(
            result='rejected-or-stopped',
            reason='admission-integrity-or-host-operation-failed',
            finished_at=datetime.datetime.now(datetime.timezone.utc).isoformat(),
        )
        completed = {r.get('target') for r in report.get('results', [])}
        report['not_attempted_targets'] = [
            target for target in SCOPES[args.scope] if target not in completed
        ]
        args.output.write_text(json.dumps(report, indent=2) + '\n')
        raise


def _plan_document(release, targets, phrase, evidence):
    """Describe a proposal without claiming that any target was contacted."""
    return {
        'mode': 'plan',
        'source_sha': release['source_sha'],
        'controller_sha': os.environ['GITHUB_SHA'],
        'targets': list(targets),
        'approval_comment': phrase,
        'ci_runs': evidence,
        'production_connectivity': 'not-checked-plan-only',
    }


def _package_download_args(release, item, folder):
    return [
        'gh',
        'release',
        'download',
        release['tag'],
        '--repo',
        REPO,
        '--pattern',
        item['filename'],
        '--dir',
        str(folder),
    ]


def _audit_document(release, targets, approval, evidence, results):
    """Limit the package inventory to hashes for the approved targets."""
    return {
        'release': release['tag'],
        'source_sha': release['source_sha'],
        'controller_sha': os.environ['GITHUB_SHA'],
        'targets': list(targets),
        'package_hashes': {
            PLATFORMS[target]: {
                name: item['sha256']
                for name, item in release['platforms'][PLATFORMS[target]].items()
            }
            for target in targets
        },
        'approval': approval,
        'ci_runs': evidence,
        'results': results,
    }


def execute(args):
    targets = SCOPES[args.scope]
    require(
        os.environ.get('GITHUB_REPOSITORY') == REPO
        and os.environ.get('GITHUB_REF') == 'refs/heads/main'
        and os.environ.get('GITHUB_EVENT_NAME') == 'workflow_dispatch',
        'Trusted main dispatch required',
    )
    run_id, attempt = int(os.environ['GITHUB_RUN_ID']), int(os.environ['GITHUB_RUN_ATTEMPT'])
    published = api(f'repos/{REPO}/releases/{args.release_id}')
    # gh release download handles redirect authentication without forwarding
    # the API token to a user-provided URL. Destination is an isolated directory.
    with tempfile.TemporaryDirectory(prefix='liner-deploy-') as temporary:
        folder = Path(temporary)
        envelope, release = read_published_release(published, folder)
        require(release['release_id'] == args.release_id, 'Release identity mismatch')
        initial = json.loads(args.output.read_text())
        initial.update(source_sha=release['source_sha'], release=release['tag'])
        args.output.write_text(json.dumps(initial, indent=2) + '\n')
        evidence, published = fresh_evidence(
            release, scope=args.scope, connectivity=args.mode == 'apply'
        )
        phrase = approval_phrase(release, run_id, attempt, targets)
        if args.mode == 'plan':
            plan = _plan_document(release, targets, phrase, evidence)
            args.output.write_text(json.dumps(plan, indent=2) + '\n')
            print(phrase)
            return
        require(
            evidence['freebsd_service_upgrade_verified'],
            'Full isolated FreeBSD package/service upgrade acceptance is missing; apply remains disabled',
        )
        actor = validate_environment(
            api(f'repos/{REPO}/environments/production-release'),
            api(f'repos/{REPO}/environments/production-release/deployment-branch-policies'),
            api(f'repos/{REPO}/actions/runs/{run_id}/approvals'),
            release,
            run_id,
            attempt,
            targets=targets,
        )
        key = folder / 'ssh-key'
        key.write_text(os.environ['ID_ED25519_LN_DEPLOY'])
        key.chmod(0o600)
        for target in targets:
            packages = release['platforms'][PLATFORMS[target]]
            for item in packages.values():
                subprocess.run(_package_download_args(release, item, folder), check=True)
                path = folder / item['filename']
                require(
                    path.stat().st_size == item['size'] and digest_file(path) == item['sha256'],
                    'Downloaded release package checksum mismatch',
                )
        # Revalidate current-main and CI after approval and package download.
        evidence, _ = fresh_evidence(release, scope=args.scope)
        require(
            evidence['freebsd_service_upgrade_verified'],
            'FreeBSD upgrade evidence changed before apply',
        )
        # Mint only after downloads and final evidence checks, so the one-hour
        # authorization window is not consumed while preparing packages.
        auth = authorization(
            release,
            run_id,
            attempt,
            actor,
            freebsd_previous_version=evidence['freebsd_previous_version'],
            targets=targets,
        )
        signed_auth = sign(auth, os.environ['LN_DEPLOY_AUTH_KEY'].encode())
        results = []

        def save_audit():
            approval = {'run_id': run_id, 'run_attempt': attempt, 'actor_id': actor}
            audit = _audit_document(release, targets, approval, evidence, results)
            args.output.write_text(json.dumps(audit, indent=2) + '\n')

        save_audit()
        try:

            def apply(target, doc, approval):
                return record_target(
                    target,
                    release,
                    lambda: transport(target, envelope, signed_auth, folder, key),
                    results,
                    save_audit,
                )

            rollout(release, auth, apply, dry_run=False)
        finally:
            key.unlink(missing_ok=True)


if __name__ == '__main__':
    try:
        main()
    except Exception:
        print(
            'DEPLOYMENT REJECTED: admission, integrity or host operation failed; later targets were not updated',
            file=sys.stderr,
        )
        raise SystemExit(1)
