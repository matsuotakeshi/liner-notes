"""Cross-OS release-candidate set regression tests using synthetic artifacts."""

from contextlib import contextmanager
import hashlib
import io
import os
import zipfile
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import json
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from release_manifest import create
from verify_release_set import (
    APPARMOR_PLATFORM,
    SOLARIS_ARCHIVE,
    SOLARIS_PLATFORM,
    X86_CHECKS,
    X86_PLATFORMS,
    verify_set,
    verify_x86,
)
import release_manifest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ci"))
import package_reuse

SHA = "a" * 40
SPECS = {
    "debian13": {
        "liner-notes": "liner-notes_0.74-1_amd64.deb",
        "liner-notes-web": "liner-notes-web_0.74-1_all.deb",
        "liner-notes-link": "liner-notes-link_0.74-1_all.deb",
    },
    "rocky10": {
        "liner-notes": "liner-notes-0.74-1.el10.x86_64.rpm",
        "liner-notes-web": "liner-notes-web-0.74-1.el10.x86_64.rpm",
        "liner-notes-link": "liner-notes-link-0.74-1.el10.x86_64.rpm",
    },
    "freebsd15": {"liner-notes": "liner-notes-0.74.pkg"},
}


def fixture(root, platform, source_sha=SHA, product_version="0.74"):
    folder = root / platform
    folder.mkdir()
    version = product_version if platform == "freebsd15" else product_version + "-1"
    packages = {
        name: filename.replace("0.74", product_version)
        for name, filename in SPECS[platform].items()
    }
    sums = []
    for name, filename in packages.items():
        data = (platform + "-" + name).encode()
        (folder / filename).write_bytes(data)
        sums.append(
            hashlib.sha256(data).hexdigest()
            + "  "
            + ("./" if platform != "freebsd15" else "")
            + filename
        )
    create(
        SimpleNamespace(
            platform=platform,
            source_sha=source_sha,
            version=version,
            directory=str(folder),
            package=[name + "=" + filename for name, filename in packages.items()],
        )
    )
    (folder / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="ascii")
    info = "source_sha=" + source_sha + "\n"
    if platform == "freebsd15":
        # Match the real FreeBSD CI BUILD-INFO.txt key with digits.
        info += "platform=freebsd15\nsource_archive_sha256=" + "f" * 64 + "\n"
    (folder / "BUILD-INFO.txt").write_text(info, encoding="utf-8")
    return folder


@contextmanager
def base_release_set():
    with tempfile.TemporaryDirectory() as path:
        root = Path(path)
        for platform in SPECS:
            fixture(root, platform)
        yield root


def x86_fixture(root, target):
    folder = root / target
    folder.mkdir()
    version, architecture, operating_system = {
        'freebsd14-i386': ('0.74', 'i386', '14.5-RELEASE'),
        'debian12-i386': (
            '0.74-1~deb12',
            'i386',
            'Debian GNU/Linux 12 (bookworm) (12)',
        ),
        'opensuse-tumbleweed-i586': (
            '0.74-1.suse',
            'i586',
            'openSUSE Tumbleweed (20261204)',
        ),
    }[target]
    names, sums, hashes = [], [], {}
    for name in release_manifest.PLATFORMS[target]:
        core = name == 'liner-notes'
        if target == 'freebsd14-i386':
            filename = f'{name}-{version}-freebsd14-i386.pkg'
        elif target == 'debian12-i386':
            filename = f'{name}_{version}_{architecture if core else "all"}.deb'
        else:
            filename = f'{name}-{version}.{architecture if core else "noarch"}.rpm'
        data = (target + '/' + name).encode()
        (folder / filename).write_bytes(data)
        names.append(f'{name}={filename}')
        hashes[name] = hashlib.sha256(data).hexdigest()
        sums.append(f'{hashes[name]}  {filename}\n')
    create(
        SimpleNamespace(
            platform=target,
            source_sha=SHA,
            version=version,
            directory=str(folder),
            package=names,
        )
    )
    (folder / 'SHA256SUMS').write_text(''.join(sums), encoding='ascii')
    (folder / 'BUILD-INFO.txt').write_text(
        f'source_sha={SHA}\nplatform={target}\narchitecture={architecture}\nversion={version}\n',
        encoding='ascii',
    )
    receipt = folder / 'X86-ACCEPTANCE.json'
    record = {
        'schema': 1,
        'source_sha': SHA,
        'platform': target,
        'version': version,
        'packages': hashes,
        'checks': dict.fromkeys(X86_CHECKS, 'passed'),
        'architecture': architecture,
        'os_version': operating_system,
    }
    receipt.write_text(json.dumps(record), encoding='ascii')
    return receipt, record


class ReuseArtifacts:
    """In-memory workflow runs and downloads for the two-generation reuse test."""

    def __init__(self, origin_sha):
        account = {'id': package_reuse.REPOSITORY_ID}
        old_run = {
            'id': 10,
            'head_sha': origin_sha,
            'run_attempt': 1,
            'run_number': 10,
            'workflow_id': 5,
            'head_branch': 'main',
            'event': 'push',
            'repository': account,
            'head_repository': account,
            'status': 'completed',
            'conclusion': 'success',
        }
        current = dict(old_run, id=11, head_sha=SHA, run_number=11)
        self.origin_sha = origin_sha
        self.account = account
        self.old_run = old_run
        self.current = current
        self.artifacts = {}
        self.archives = {}

    def archive(self, run, name, artifact_id, files):
        memory = io.BytesIO()
        with zipfile.ZipFile(memory, 'w') as bundle:
            for path in files:
                bundle.write(path, path.name)
        data = memory.getvalue()
        self.artifacts[run['id']] = {
            'name': name,
            'id': artifact_id,
            'expired': False,
            'size_in_bytes': len(data),
            'digest': 'sha256:' + hashlib.sha256(data).hexdigest(),
            'workflow_run': {
                'id': run['id'],
                'head_sha': run['head_sha'],
                'head_branch': 'main',
                'repository_id': self.account['id'],
                'head_repository_id': self.account['id'],
            },
        }
        self.archives[artifact_id] = data

    def github(self, path, stdout=None):
        if stdout is not None:
            stdout.write(self.archives[int(path.split('/')[2])])
        elif '/runs?branch=' in path:
            record = self.old_run if f'head_sha={self.origin_sha}' in path else self.current
            return {'total_count': 1, 'workflow_runs': [record]}
        elif path.endswith('/artifacts?per_page=100'):
            artifact = self.artifacts[int(path.split('/')[2])]
            return {'total_count': 1, 'artifacts': [artifact]}
        else:
            return {'id': 5}


class NativeBuildTests(unittest.TestCase):
    def setUp(self):
        from x86_package import verify_candidate, write_candidate

        self.verify_candidate = verify_candidate
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.candidates = {}
        for platform in X86_PLATFORMS:
            receipt, record = x86_fixture(Path(temp.name), platform)
            info = {key: record[key] for key in ("platform", "architecture", "os_version")}
            write_candidate(receipt.parent, info, SHA, record["version"], {})
            target = "opensuse-i586" if platform == "opensuse-tumbleweed-i586" else platform
            self.candidates[platform] = (target, receipt.parent)

    def test_build_and_release_require_the_same_provenance(self):
        for platform, (target, folder) in self.candidates.items():
            self.verify_candidate(folder, target, SHA)
            verify_x86(folder, platform, SHA, "0.74")
            info = folder / "BUILD-INFO.txt"
            original = info.read_text(encoding="ascii")
            for key in ("platform", "architecture", "version"):
                with self.subTest(platform=platform, key=key):
                    lines = [
                        key + "=different" if line.startswith(key + "=") else line
                        for line in original.splitlines()
                    ]
                    info.write_text("\n".join(lines) + "\n", encoding="ascii")
                    with self.assertRaisesRegex(ValueError, "32-bit package provenance"):
                        self.verify_candidate(folder, target, SHA)
                    with self.assertRaisesRegex(ValueError, "32-bit build provenance"):
                        verify_x86(folder, platform, SHA, "0.74")

    def test_native_checks_are_required_and_cannot_replace_service_acceptance(self):
        for platform, (target, folder) in self.candidates.items():
            (folder / "X86-ACCEPTANCE.json").unlink()
            self.verify_candidate(folder, target, SHA)
            with self.assertRaisesRegex(ValueError, "Missing or unsafe 32-bit acceptance"):
                verify_x86(folder, platform, SHA, "0.74")
            report = folder / "X86-CANDIDATE.json"
            data = json.loads(report.read_text(encoding="utf8"))
            checks = dict.fromkeys(("elf32", "dependencies", "make-check", "ssh"), "passed")
            self.assertEqual(data["checks"], checks)
            for key in checks:
                with self.subTest(platform=platform, missing=key):
                    data["checks"] = {k: v for k, v in checks.items() if k != key}
                    report.write_text(json.dumps(data), encoding="utf8")
                    with self.assertRaisesRegex(ValueError, "missing build or regression evidence"):
                        self.verify_candidate(folder, target, SHA)

    def test_candidate_report_identity_and_check_results_must_match(self):
        for platform, (target, folder) in self.candidates.items():
            report = folder / "X86-CANDIDATE.json"
            original = json.loads(report.read_text(encoding="utf8"))
            for key in ("source_sha", "platform", "architecture", "version"):
                with self.subTest(platform=platform, changed=key):
                    changed = {**original, key: "b" * 40 if key == "source_sha" else "different"}
                    report.write_text(json.dumps(changed), encoding="utf8")
                    with self.assertRaisesRegex(ValueError, "candidate report differs"):
                        self.verify_candidate(folder, target, SHA)

            # A service check cannot be substituted for the exact set of build checks.
            for key, status in (("ssh", "pending"), ("cross-arch-link", "passed")):
                with self.subTest(platform=platform, check=key):
                    checks = {**original["checks"], key: status}
                    report.write_text(json.dumps(dict(original, checks=checks)), encoding="utf8")
                    with self.assertRaisesRegex(ValueError, "missing build or regression evidence"):
                        self.verify_candidate(folder, target, SHA)

    def test_candidate_report_must_be_a_local_regular_file(self):
        # Model the link without requiring symlink creation privileges on the test host.
        is_link = Path.is_symlink
        for platform, (target, folder) in self.candidates.items():
            report = folder / "X86-CANDIDATE.json"

            def linked(path):
                return path == report or is_link(path)

            with (
                self.subTest(platform=platform, kind="link"),
                patch.object(Path, "is_symlink", linked),
            ):
                with self.assertRaisesRegex(ValueError, "Missing native candidate report"):
                    self.verify_candidate(folder, target, SHA)
            with self.subTest(platform=platform, kind="missing"):
                report.unlink()
                with self.assertRaisesRegex(ValueError, "Missing native candidate report"):
                    self.verify_candidate(folder, target, SHA)


class ReleaseSetTests(unittest.TestCase):
    def prepare_reuse_inputs(self, debian, older):
        proof = {
            'platform': 'debian13',
            'source_sha': older,
            'input_sha256': 'd' * 64,
            'run_id': 10,
            'run_attempt': 1,
            'artifact_id': 20,
            'artifact_digest': 'sha256:' + 'e' * 64,
        }
        (debian / 'VERIFIED-ORIGIN.json').write_text(json.dumps(proof), encoding='utf-8')
        evaluation = dict(
            proof,
            source_sha=SHA,
            run_id=11,
            run_attempt=2,
            artifact_id=21,
            artifact_digest='sha256:' + 'f' * 64,
        )
        inputs = dict(
            schema=1,
            platform='debian13',
            source_sha=older,
            run_attempt=1,
            input_sha256='d' * 64,
        )
        package_reuse.write_json(debian / 'BUILD-INPUTS.json', inputs)
        return proof, evaluation, inputs

    def check_inconsistent_reuse_records(self, root, debian, proof, evaluation, inputs, older):
        for name, original, changes in (
            (
                'VERIFIED-ORIGIN.json',
                proof,
                [dict(run_id=True), dict(artifact_digest='invalid'), dict(run_attempt=2)],
            ),
            (
                'REUSE-EVALUATION.json',
                evaluation,
                [
                    dict(source_sha=older),
                    dict(artifact_id=20),
                    dict(input_sha256='c' * 64),
                    dict(run_id=10),
                ],
            ),
            (
                'BUILD-INPUTS.json',
                inputs,
                [
                    dict(schema=True),
                    dict(run_attempt=True),
                    dict(platform='rocky10'),
                    dict(input_sha256='e' * 64),
                ],
            ),
        ):
            for change in changes:
                package_reuse.write_json(debian / name, dict(original, **change))
                with self.subTest(file=name, change=change), self.assertRaises(ValueError):
                    verify_set(root, SHA, incremental=True)
            package_reuse.write_json(debian / name, original)

    def test_incremental_set_preserves_source_and_still_verifies_package_bytes(self):
        older = 'b' * 40
        with tempfile.TemporaryDirectory() as path:
            root = Path(path)
            fixture(root, 'freebsd15')
            fixture(root, 'rocky10')
            debian = fixture(root, 'debian13', source_sha=older)
            proof, evaluation, inputs = self.prepare_reuse_inputs(debian, older)
            with self.assertRaisesRegex(ValueError, 'Missing or unsafe'):
                verify_set(root, SHA, incremental=True)
            package_reuse.write_json(debian / 'REUSE-EVALUATION.json', evaluation)
            with self.assertRaisesRegex(ValueError, 'Unexpected reuse'):
                verify_set(root, SHA)
            summary = verify_set(root, SHA, incremental=True)
            self.assertEqual(summary['kind'], 'incremental-candidates')
            self.assertEqual(summary['platforms']['debian13']['source_sha'], older)
            self.assertEqual(summary['platforms']['debian13']['origin'], proof)
            self.assertEqual(summary['platforms']['debian13']['evaluation'], evaluation)
            self.check_inconsistent_reuse_records(root, debian, proof, evaluation, inputs, older)
            self.assertEqual(summary['platforms']['rocky10']['source_sha'], SHA)
            (debian / SPECS['debian13']['liner-notes']).write_bytes(b'changed')
            with self.assertRaisesRegex(ValueError, 'failed checksum'):
                verify_set(root, SHA, incremental=True)

    def prepare_candidate(self, root, platform, origin_sha, archive, old_run):
        source = fixture(root, platform, source_sha=origin_sha)
        package_reuse.write_json(
            source / 'BUILD-INPUTS.json',
            {
                'schema': 1,
                'platform': platform,
                'source_sha': origin_sha,
                'run_attempt': 1,
                'input_sha256': 'c' * 64,
            },
        )
        archive(old_run, 'liner-notes-debian13-packages', 20, source.iterdir())
        candidate = root / 'candidate'
        candidate.mkdir()
        package_reuse.write_json(candidate / '.inputs.json', {'key': 'c' * 64})
        return candidate

    def check_collected_origin(self, root, result, platform, verified, artifacts):
        # Continue through the final collector, not just the origin pointer.
        assembled = root / 'assembled'
        assembled.mkdir()
        fixture(assembled, 'rocky10')
        fixture(assembled, 'freebsd15')
        result.rename(assembled / platform)
        receipt = verify_set(assembled, SHA, incremental=True)['platforms'][platform]
        self.assertEqual(receipt['origin'], verified)
        self.assertEqual(receipt['evaluation']['run_id'], 11)
        self.assertEqual(receipt['evaluation']['artifact_id'], 21)
        self.assertEqual(receipt['evaluation']['artifact_digest'], artifacts[11]['digest'])

    def test_verified_package_is_carried_through_the_next_release_set(self):
        platform = 'debian13'
        origin_sha = 'b' * 40
        runs = ReuseArtifacts(origin_sha)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            candidate = self.prepare_candidate(
                root, platform, origin_sha, runs.archive, runs.old_run
            )
            with (
                patch.object(package_reuse, 'api', side_effect=runs.github),
                patch.object(
                    package_reuse.subprocess, 'run', return_value=SimpleNamespace(returncode=0)
                ),
                patch.dict(os.environ, SOURCE_SHA=SHA, RUN_ATTEMPT='1'),
            ):
                package_reuse.previous(platform, origin_sha, SHA, root / 'reference.json')
                package_reuse.reuse(platform, root / 'reference.json', candidate)
                runs.archive(
                    runs.current, 'incremental-origin-debian13', 21, [candidate / 'REUSED.json']
                )
                result = root / 'result'
                result.mkdir()
                package_reuse.collect(platform, SHA, result)
                verified = package_reuse.read_json(result / 'VERIFIED-ORIGIN.json')
                self.assertEqual(verified['source_sha'], origin_sha)
                self.assertEqual(verified['artifact_id'], 20)
                self.assertEqual(verified, package_reuse.read_json(root / 'reference.json'))
                self.check_collected_origin(root, result, platform, verified, runs.artifacts)
                runs.old_run['conclusion'] = 'failure'
                with self.assertRaisesRegex(ValueError, 'Latest run'):
                    package_reuse.previous(platform, origin_sha, SHA, root / 'absent.json')

    def test_x86_opt_in_requires_all_os_and_complete_exact_receipts(self):
        with base_release_set() as root:
            self.assertEqual(verify_set(root, SHA)['components'], {})
            with self.assertRaisesRegex(ValueError, 'Missing or unsafe 32-bit candidate'):
                verify_set(root, SHA, require_x86=True)
            receipts = [x86_fixture(root, target) for target in X86_PLATFORMS]
            self.assertEqual(
                set(verify_set(root, SHA, require_x86=True)['components']), set(X86_PLATFORMS)
            )
            receipt, record = receipts[-1]
            record['checks']['remove'] = 'pending'
            receipt.write_text(json.dumps(record), encoding='ascii')
            with self.assertRaisesRegex(ValueError, '32-bit acceptance is incomplete'):
                verify_set(root, SHA, require_x86=True)
            self.assertNotIn(X86_PLATFORMS[-1], verify_set(root, SHA)['components'])

    def test_apparmor_must_match_debian_version_source_and_checksums(self):
        with base_release_set() as root:
            self.assertNotIn(APPARMOR_PLATFORM, verify_set(root, SHA)["components"])
            with self.assertRaisesRegex(ValueError, "Missing or unsafe AppArmor"):
                verify_set(root, SHA, require_apparmor=True)
            folder = root / APPARMOR_PLATFORM
            folder.mkdir()
            name = "liner-notes-apparmor_0.74-1_all.deb"
            package = folder / name
            package.write_bytes(b"optional deb")
            checksum = hashlib.sha256(package.read_bytes()).hexdigest()
            (folder / "BUILD-INFO.txt").write_text(f"source_sha={SHA}\n", encoding="ascii")
            (folder / "SHA256SUMS").write_text(f"{checksum}  ./{name}\n", encoding="ascii")
            args = SimpleNamespace(
                platform=APPARMOR_PLATFORM,
                version="0.74-1",
                source_sha=SHA,
                directory=str(folder),
                package=["liner-notes-apparmor=" + name],
            )
            create(args)
            component = verify_set(root, SHA, require_apparmor=True)["components"][
                APPARMOR_PLATFORM
            ]
            self.assertEqual(component["version"], "0.74-1")
            self.assertEqual(component["packages"]["liner-notes-apparmor"]["sha256"], checksum)
            manifest = folder / "RELEASE-MANIFEST.json"
            record = json.loads(manifest.read_text(encoding="utf-8"))
            for field, value in (("version", "0.75-1"), ("source_sha", "b" * 40)):
                modified = {**record, field: value}
                manifest.write_text(json.dumps(modified), encoding="utf-8")
                with self.assertRaises(ValueError):
                    verify_set(root, SHA, require_apparmor=True)
            manifest.write_text(json.dumps(record), encoding="utf-8")
            package.write_bytes(b"different")
            with self.assertRaises(ValueError):
                verify_set(root, SHA, require_apparmor=True)

    def test_solaris_optional_and_required_receipt(self):
        with base_release_set() as root:
            self.assertNotIn(SOLARIS_PLATFORM, verify_set(root, SHA)["components"])
            with self.assertRaisesRegex(ValueError, "Solaris IPS candidate directory"):
                verify_set(root, SHA, require_solaris=True)

            folder = root / SOLARIS_PLATFORM
            folder.mkdir()
            archive = folder / SOLARIS_ARCHIVE
            payload = b"synthetic Solaris archive"
            archive.write_bytes(payload)
            receipt = folder / "SOLARIS-PACKAGE.json"
            digest = hashlib.sha256(payload).hexdigest()
            record = {
                "source_sha": SHA,
                "version": "0.74",
                "archive": SOLARIS_ARCHIVE,
                "sha256": digest,
                "acceptance": "passed",
            }
            receipt.write_text(json.dumps(record))
            result = verify_set(root, SHA, require_solaris=True)
            self.assertEqual(set(result["platforms"]), set(SPECS))
            component = result["components"][SOLARIS_PLATFORM]
            self.assertEqual(component["source_sha"], SHA)
            self.assertEqual(component["version"], "0.74")
            self.assertEqual(
                component["packages"]["liner-notes"],
                {"filename": SOLARIS_ARCHIVE, "sha256": digest},
            )

            for key, value in (
                ("source_sha", "b" * 40),
                ("version", "0.75"),
                ("archive", "../" + SOLARIS_ARCHIVE),
                ("acceptance", "failed"),
            ):
                with self.subTest(key=key):
                    receipt.write_text(json.dumps(record | {key: value}))
                    with self.assertRaisesRegex(ValueError, "Solaris IPS receipt"):
                        verify_set(root, SHA)
            receipt.write_text(json.dumps(record))
            archive.write_bytes(b"tampered archive")
            with self.assertRaisesRegex(ValueError, "Solaris IPS archive SHA-256"):
                verify_set(root, SHA, require_solaris=True)

    def optional_fixture(self, root, source_sha=SHA, version="0.1.0-1.el10"):
        folder = root / "rocky10-selinux"
        folder.mkdir()
        filename = f"liner-notes-selinux-{version}.noarch.rpm"
        data = b"synthetic policy; tests mock only the RPM header reader"
        (folder / filename).write_bytes(data)
        create(
            SimpleNamespace(
                platform="rocky10-selinux",
                source_sha=source_sha,
                version=version,
                directory=str(folder),
                package=["liner-notes-selinux=" + filename],
            )
        )
        (folder / "SHA256SUMS").write_text(
            hashlib.sha256(data).hexdigest() + "  " + filename + "\n"
        )
        (folder / "BUILD-INFO.txt").write_text("source_sha=" + source_sha + "\n")
        return folder

    @patch("verify_release_set.rpm_policy_sha256", return_value="c" * 64)
    @patch.object(
        release_manifest.subprocess,
        "run",
        return_value=SimpleNamespace(
            returncode=0, stdout="liner-notes-selinux|0.3.1-2.el10|noarch"
        ),
    )
    def test_v077_selinux_requires_both_acceptances_bound_to_rpm_and_payload(self, query, payload):
        for version in ("0.77", "0.78"):
            with self.subTest(version=version):
                payload.return_value = "c" * 64
                self.check_policy_gate(version, payload)

    def selinux_install_record(self, rpm, rpm_sha):
        native = dict(
            source_sha=SHA,
            rocky_version="10.2",
            acceptance="success",
            enforcing=True,
            fresh_install=True,
            rpm_reinstall=True,
            rpm_removed=True,
            rpm_filename=rpm.name,
            host_entrypoints_preserved=True,
            rpm_sha256=rpm_sha,
            rpm_size=rpm.stat().st_size,
            policy_version="0.3.1-2.el10",
            policy_sha256="c" * 64,
            archive_sha256="d" * 64,
            runtime_sha256="e" * 64,
            baseline_policy_nevra="selinux-policy-targeted-42.1.18-4.el10_2.4.noarch",
            allow_checks=[
                "bbs",
                "ssh",
                "web",
                "link",
                "transfer",
                "backup-restore",
                "door-broker",
            ],
            deny_checks=["web-bbs-data", "door-bbs-data", "door-ssh-key", "ssh-exec"],
        )
        return native

    def selinux_upgrade_record(self, rpm_sha):
        upgrade = dict(
            source_sha=SHA,
            rocky_version="10.3",
            upgrade=True,
            previous_tag="v0.76.4",
            previous_version="0.3.1-1.el10",
            previous_rpm_sha256="596a869775196f65dd17e9c2506791e71db090e1a36b6e828d74aca40960a6e9",
            previous_policy_sha256="0585e1a07161c71cd9586611fa7e9f7ce3250c46c319e4cb261c01f90bee94e1",
            candidate_version="0.3.1-2.el10",
            candidate_rpm_sha256=rpm_sha,
            candidate_policy_sha256="c" * 64,
            base_policy_nevra="selinux-policy-targeted-43.1.12-1.el10.noarch",
        )
        return upgrade

    def invalid_install_fields(self, native):
        bad_native = {
            "source_sha": "f" * 40,
            "enforcing": 1,
            "acceptance": "failed",
            "rocky_version": "10.3",
            "fresh_install": False,
            "rpm_reinstall": False,
            "host_entrypoints_preserved": False,
            "rpm_removed": False,
            "rpm_filename": "other.rpm",
            "rpm_sha256": "d" * 64,
            "rpm_size": 0,
            "policy_version": "0.3.1-1.el10",
            "policy_sha256": "e" * 64,
            "archive_sha256": "",
            "runtime_sha256": None,
            "baseline_policy_nevra": "selinux-policy-targeted-43.1.12-1.el10.noarch",
            "allow_checks": native["allow_checks"][1:],
            "deny_checks": native["deny_checks"][1:],
        }
        return bad_native

    def invalid_upgrade_fields(self):
        bad_upgrade = {
            "source_sha": "f" * 40,
            "rocky_version": "10.2",
            "upgrade": 1,
            "previous_tag": "",
            "previous_version": "0.3.1-2.el10",
            "previous_rpm_sha256": "f" * 64,
            "previous_policy_sha256": "d" * 64,
            "candidate_version": "0.3.1-1.el10",
            "candidate_rpm_sha256": "b" * 64,
            "candidate_policy_sha256": "d" * 64,
            "base_policy_nevra": "unknown",
        }
        return bad_upgrade

    def check_policy_gate(self, version, payload):
        with tempfile.TemporaryDirectory() as path:
            root = Path(path)
            for platform in SPECS:
                fixture(root, platform, product_version=version)
            with self.assertRaisesRegex(ValueError, "requires original"):
                verify_set(root, SHA, require_x86=True)
            self.assertEqual(verify_set(root, SHA)["components"], {})
            folder = self.optional_fixture(root, version="0.3.1-2.el10")
            rpm = next(folder.glob("*.rpm"))
            rpm_sha = hashlib.sha256(rpm.read_bytes()).hexdigest()
            native_path = folder / "SELINUX-ACCEPTANCE.json"
            upgrade_path = folder / "SELINUX-UPGRADE.json"
            native = self.selinux_install_record(rpm, rpm_sha)
            upgrade = self.selinux_upgrade_record(rpm_sha)
            for target, record in ((native_path, native), (upgrade_path, upgrade)):
                with self.assertRaisesRegex(ValueError, "Missing or unsafe SELinux receipt"):
                    verify_set(root, SHA)
                target.write_text(json.dumps(record), encoding="ascii")
            accepted = verify_set(root, SHA, require_selinux=True)["components"]["rocky10-selinux"][
                "acceptance"
            ]
            for key, target, record in (
                ("native", native_path, native),
                ("upgrade", upgrade_path, upgrade),
            ):
                self.assertEqual(accepted[key], record)
                self.assertEqual(
                    accepted[key + "_receipt_sha256"],
                    hashlib.sha256(target.read_bytes()).hexdigest(),
                )
            payload.assert_called_with(rpm)
            bad_native = self.invalid_install_fields(native)
            bad_upgrade = self.invalid_upgrade_fields()
            for target, good, bad in (
                (native_path, native, bad_native),
                (upgrade_path, upgrade, bad_upgrade),
            ):
                for field, value in bad.items():
                    with self.subTest(receipt=target.name, field=field):
                        target.write_text(json.dumps(good | {field: value}), encoding="ascii")
                        with self.assertRaises(ValueError):
                            verify_set(root, SHA)
                target.write_text(json.dumps(good), encoding="ascii")
            payload.return_value = "f" * 64
            with self.assertRaisesRegex(ValueError, "SELinux receipt differs"):
                verify_set(root, SHA)

    def test_optional_policy_missing_is_not_verified_and_required_is_rejected(self):
        with base_release_set() as root:
            self.assertEqual(verify_set(root, SHA)["components"], {})
            with self.assertRaisesRegex(ValueError, "Required SELinux"):
                verify_set(root, SHA, require_selinux=True)
            result = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(Path(__file__).resolve().parents[1] / "scripts/verify_release_set.py"),
                    "--root",
                    str(root),
                    "--source-sha",
                    SHA,
                    "--require-selinux",
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(result.returncode, 1)
            self.assertIn("Required SELinux", result.stderr)

    @patch.object(
        release_manifest.subprocess,
        "run",
        return_value=SimpleNamespace(
            returncode=0, stdout="liner-notes-selinux|0.1.0-1.el10|noarch"
        ),
    )
    def test_optional_policy_keeps_its_own_version_and_exact_sha(self, query):
        with base_release_set() as root:
            folder = self.optional_fixture(root)
            result = verify_set(root, SHA, require_selinux=True)
            self.assertEqual(result["version"], "0.74")
            self.assertEqual(set(result["platforms"]), set(SPECS))
            component = result["components"]["rocky10-selinux"]
            self.assertEqual(component["version"], "0.1.0-1.el10")
            self.assertEqual(component["source_sha"], SHA)
            self.assertEqual(set(component["packages"]), {"liner-notes-selinux"})
            manifest = folder / "RELEASE-MANIFEST.json"
            document = json.loads(manifest.read_text())
            document["source_sha"] = "b" * 40
            manifest.write_text(json.dumps(document))
            with self.assertRaisesRegex(ValueError, "Source revision"):
                verify_set(root, SHA)

    @patch.object(
        release_manifest.subprocess,
        "run",
        return_value=SimpleNamespace(
            returncode=0, stdout="liner-notes-selinux|0.1.0-1.el10|noarch"
        ),
    )
    def test_optional_policy_rejects_hash_build_info_or_version_tampering(self, query):
        for tampering in ("hash", "build", "version", "missing"):
            with self.subTest(tampering=tampering), base_release_set() as root:
                folder = self.optional_fixture(root)
                if tampering == "hash":
                    next(folder.glob("*.rpm")).write_bytes(b"changed")
                elif tampering == "build":
                    (folder / "BUILD-INFO.txt").write_text("source_sha=" + "b" * 40 + "\n")
                elif tampering == "version":
                    manifest = folder / "RELEASE-MANIFEST.json"
                    doc = json.loads(manifest.read_text())
                    doc["version"] = "0.1.1-1.el10"
                    manifest.write_text(json.dumps(doc))
                else:
                    next(folder.glob("*.rpm")).unlink()
                with self.assertRaises(ValueError):
                    verify_set(root, SHA)

    def test_valid_three_os_release_set(self):
        with base_release_set() as root:
            result = verify_set(root, SHA)
            self.assertEqual(result["version"], "0.74")
            self.assertEqual(set(result["platforms"]), set(SPECS))

    def test_artifact_filenames_bind_the_declared_version(self):
        for platform in SPECS:
            with self.subTest(platform=platform), tempfile.TemporaryDirectory() as path:
                folder = fixture(Path(path), platform)
                manifest = folder / "RELEASE-MANIFEST.json"
                data = json.loads(manifest.read_text())
                data["version"] = data["version"].replace("0.74", "0.75")
                manifest.write_text(json.dumps(data), encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "filename and manifest version"):
                    release_manifest.verify(
                        SimpleNamespace(
                            manifest=manifest, platform=platform, source_sha=SHA, version=None
                        )
                    )

    def test_mismatched_source_sha(self):
        with tempfile.TemporaryDirectory() as path:
            root = Path(path)
            for platform in SPECS:
                fixture(root, platform, "b" * 40 if platform == "rocky10" else SHA)
            with self.assertRaises(ValueError):
                verify_set(root, SHA)

    def test_tampering_and_missing_platform(self):
        with base_release_set() as root:
            (root / "freebsd15" / "liner-notes-0.74.pkg").write_bytes(b"modified")
            with self.assertRaises(ValueError):
                verify_set(root, SHA)
        with tempfile.TemporaryDirectory() as path:
            root = Path(path)
            for platform in ("rocky10", "debian13"):
                fixture(root, platform)
            with self.assertRaises(ValueError):
                verify_set(root, SHA)

    def test_reject_malformed_or_duplicate_build_info_keys(self):
        with base_release_set() as root:
            info = root / "freebsd15" / "BUILD-INFO.txt"
            valid = info.read_text(encoding="utf-8")
            for bad in (
                "source_sha=" + SHA + "\nsource_sha=" + SHA + "\n",
                "Source_sha=" + SHA + "\n",
                "1source_sha=" + SHA + "\n",
                "source_sha=" + SHA + "\ninvalid-key=value\n",
            ):
                with self.subTest(bad=bad):
                    info.write_text(bad, encoding="utf-8")
                    with self.assertRaisesRegex(ValueError, "Invalid or duplicate BUILD-INFO key"):
                        verify_set(root, SHA)
            info.write_text(valid, encoding="utf-8")
            self.assertEqual(verify_set(root, SHA)["version"], "0.74")

    def test_reject_mismatched_base_versions(self):
        with base_release_set() as root:
            folder = root / "freebsd15"
            import json

            manifest = folder / "RELEASE-MANIFEST.json"
            data = json.loads(manifest.read_text())
            data["version"] = "0.75"
            manifest.write_text(json.dumps(data), encoding="utf-8")
            with self.assertRaises(ValueError):
                verify_set(root, SHA)

    def test_reject_bad_build_commit(self):
        with base_release_set() as root:
            (root / "rocky10" / "BUILD-INFO.txt").write_text("source_sha=" + "b" * 40 + "\n")
            with self.assertRaises(ValueError):
                verify_set(root, SHA)

    def test_checksum_and_version_mismatch(self):
        with base_release_set() as root:
            (root / "debian13" / "SHA256SUMS").write_text("not-a-hash\n")
            with self.assertRaises(ValueError):
                verify_set(root, SHA)


if __name__ == "__main__":
    unittest.main(verbosity=2)
