"""Contract tests for intake of package CI and separately reviewed OS trials."""

import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import x86_service_acceptance as audit

SHA = "a" * 40
OLD_SHA = "b" * 40
P = "opensuse-tumbleweed-i586"


def dump(path, obj):
    path.write_text(json.dumps(obj), encoding="utf-8")


def write_archive(path, entries):
    with zipfile.ZipFile(path, "w") as archive:
        for name, data in entries.items():
            archive.writestr(name, data)


def packages(platform, version):
    def package(role):
        if platform == P:
            return role + "-" + version + (".i586.rpm" if role == "liner-notes" else ".noarch.rpm")
        return role + "_" + version + ("_i386.deb" if role == "liner-notes" else "_all.deb")

    return {
        role: {
            "filename": package(role),
            "sha256": hashlib.sha256((role + version).encode()).hexdigest(),
            "size": len(role + version),
        }
        for role in (*audit.SERVICES, "liner-notes-apparmor")
    }


class AcceptanceTest(unittest.TestCase):
    def write_package_candidate(self):
        self.metadata = {
            "schema": 1,
            "source_sha": SHA,
            "platform": P,
            "version": "0.77-2.suse",
            "packages": packages(P, "0.77-2.suse"),
        }
        os_version = "openSUSE Tumbleweed (20261203)"
        self.native = {
            "source_sha": SHA,
            "platform": P,
            "architecture": "i586",
            "version": "0.77-2.suse",
            "os_version": os_version,
            "checks": dict.fromkeys(audit.COMMON, "passed"),
        }
        candidate_json = json.dumps(self.native).encode()
        sqlite = b"synthetic fixture"
        (self.candidates / "X86-CANDIDATE.json").write_bytes(candidate_json)
        (self.candidates / "sqlite-roundtrip.tar.gz").write_bytes(sqlite)
        candidate = self.candidates / "PACKAGE.zip"
        write_archive(
            candidate,
            {
                "RELEASE-MANIFEST.json": json.dumps(self.metadata),
                "X86-CANDIDATE.json": candidate_json,
                "sqlite-roundtrip.tar.gz": sqlite,
            },
        )
        return candidate, os_version

    def write_workflow_records(self):
        run = {
            "head_sha": SHA,
            "id": 123,
            "workflow_id": 456,
            "run_attempt": 1,
            "head_branch": "main",
            "event": "workflow_dispatch",
            "display_title": "32-bit Package CI (package / all)",
            "path": ".github/workflows/x86-package.yml",
            "repository": {"id": 321, "full_name": "matsuotakeshi/liner-notes"},
            "status": "completed",
            "conclusion": "success",
        }
        run["head_repository"] = dict(run["repository"])
        dump(self.trials / "CI-RUN.json", run)
        jobs = []
        for name, step in (
            ("packages", "Run on each selected guest"),
            ("sqlite-readback", "Reopen the returned databases with the same source on amd64"),
            (
                "opensuse-transactions",
                "Install the candidate RPMs and exercise real i586 and amd64 link peers",
            ),
        ):
            jobs.append(
                {
                    "name": name,
                    "id": len(jobs) + 1,
                    "run_id": 123,
                    "run_attempt": 1,
                    "head_sha": SHA,
                    "head_branch": "main",
                    "status": "completed",
                    "conclusion": "success",
                    "started_at": "2026-12-05T12:00:00Z",
                    "completed_at": "2026-12-05T12:15:00Z",
                    "steps": [{"name": step, "status": "completed", "conclusion": "success"}],
                }
            )
        self.jobs = {"jobs": jobs}
        dump(self.trials / "CI-JOBS.json", self.jobs)

    def write_installed_link(self, os_version):
        self.link = {
            "schema": 1,
            "platform": P,
            "source_sha": SHA,
            "version": self.metadata["version"],
            "packages": {
                r: self.metadata["packages"][r]["sha256"]
                for r in ("liner-notes", "liner-notes-link")
            },
            "native_os_version": os_version,
            "link_test_os_id": "20261205",
            "elf32_sha256": "1" * 64,
            "elf64_sha256": "2" * 64,
            "link_cli": "/usr/bin/liner-notes-link",
            "checks": {"cross-arch-link": "passed"},
        }
        link = self.trials / "X86-LINK.zip"
        write_archive(link, {"X86-LINK.json": json.dumps(self.link)})
        return link

    def write_artifact_metadata(self, candidate, link):
        self.artifacts = {"artifacts": []}
        for name, path in (("packages", candidate), ("installed-link", link)):
            self.artifacts["artifacts"].append(
                {
                    "name": "liner-notes-opensuse-i586-" + name,
                    "id": len(self.artifacts["artifacts"]) + 17,
                    "size_in_bytes": path.stat().st_size,
                    "created_at": "2026-12-05T12:10:00Z",
                    "digest": "sha256:" + audit.digest(path),
                    "workflow_run": {
                        "head_sha": SHA,
                        "id": 123,
                        "repository_id": 321,
                        "head_repository_id": 321,
                        "head_branch": "main",
                    },
                }
            )
        dump(self.trials / "CI-ARTIFACTS.json", self.artifacts)

    def write_service_checks(self, candidate):
        environment = ["Linux test i686 GNU/Linux", "systemd 262", 'VERSION_ID="20261205"']
        trace = [
            *environment,
            "source SHA: " + SHA,
            "0.76.4 to 0.77 upgrade: unverified; no previously installed baseline",
        ]
        for line, count in audit.SUSE_STEPS.items():
            trace.extend([line] * count)
        serial = self.trials / "SYSTEMD-CHECKPOINTS.txt"
        serial.write_text("\n".join(trace) + "\n", encoding="utf-8")
        self.service = {
            "result": "passed",
            "source_sha": SHA,
            "platform": P,
            "version": self.metadata["version"],
            "package_version_and_checksums": self.metadata,
            "serial_checkpoints_sha256": audit.digest(serial),
            "checkpoints": audit.SUSE_STEPS,
            "guest_environment": environment,
            "ci": {
                "source_sha": SHA,
                "ci_run_id": 123,
                "producing_job_id": 1,
                "job_conclusion": "success",
                "artifact_id": 17,
                "artifact_sha256": audit.digest(candidate),
            },
        }
        dump(self.trials / "SERVICES.json", self.service)

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.trials = Path(temporary.name) / "trials"
        self.candidates = Path(temporary.name) / "candidate"
        self.trials.mkdir()
        self.candidates.mkdir()
        candidate, os_version = self.write_package_candidate()
        self.write_workflow_records()
        link = self.write_installed_link(os_version)
        self.write_artifact_metadata(candidate, link)
        self.write_service_checks(candidate)

    def collect(self):
        return audit.collect_acceptance(self.trials, self.candidates, P, SHA, self.metadata)

    def test_current_install_does_not_certify_old_upgrade(self):
        receipt = self.collect()
        self.assertEqual(receipt["checks"].pop("upgrade"), "unverified")
        self.assertEqual(list(receipt["checks"].values()), ["passed"] * 9)
        self.assertEqual(receipt["scope"]["service_test_snapshot"], "20261205")

    def test_required_amd64_readback_step(self):
        self.jobs["jobs"][1]["steps"][0]["conclusion"] = "skipped"
        dump(self.trials / "CI-JOBS.json", self.jobs)
        with self.assertRaises(ValueError):
            self.collect()

    def test_github_json_format_and_unrelated_metadata_do_not_change_receipt(self):
        first = self.collect()
        for filename in ("CI-RUN.json", "CI-JOBS.json", "CI-ARTIFACTS.json"):
            path = self.trials / filename
            data = json.loads(path.read_bytes())
            data["updated_at"] = "2026-12-06T12:00:01Z"
            path.write_text(json.dumps(data, indent=4, sort_keys=True), encoding="utf-8")
        self.assertEqual(first, self.collect())
        self.assertEqual(first["package_workflow_run_attempt"], 1)
        self.assertEqual(first["package_artifact"]["producing_job_id"], first["jobs"]["packages"])
        self.assertEqual(
            first["scope"]["installed_link"]["producing_job_id"],
            first["jobs"]["opensuse-transactions"],
        )
        path = self.trials / "SERVICES.json"
        path.write_text(json.dumps(self.service, indent=4, sort_keys=True), encoding="utf-8")
        self.assertNotEqual(
            first["evidence_sha256"]["SERVICES.json"],
            self.collect()["evidence_sha256"]["SERVICES.json"],
        )

    def test_old_attempt_artifact_is_rejected(self):
        self.artifacts["artifacts"][1]["created_at"] = "2026-12-04T12:10:00Z"
        dump(self.trials / "CI-ARTIFACTS.json", self.artifacts)
        with self.assertRaisesRegex(ValueError, "producing job attempt"):
            self.collect()

    def test_unrelated_candidate_source(self):
        with self.assertRaises(ValueError):
            audit.collect_acceptance(self.trials, self.candidates, P, OLD_SHA, self.metadata)

    def test_candidate_zip_must_match_github_digest(self):
        with (self.candidates / "PACKAGE.zip").open("ab") as stream:
            stream.write(b"changed")
        with self.assertRaises(ValueError):
            self.collect()

    def test_sqlite_fixture_must_match(self):
        (self.candidates / "sqlite-roundtrip.tar.gz").write_bytes(b"different")
        with self.assertRaises(ValueError):
            self.collect()

    def test_installed_link_evidence_from_different_packages(self):
        self.link["packages"]["liner-notes-link"] = "0" * 64
        link = self.trials / "X86-LINK.zip"
        write_archive(link, {"X86-LINK.json": json.dumps(self.link)})
        entry = self.artifacts["artifacts"][1]
        entry.update(size_in_bytes=link.stat().st_size, digest="sha256:" + audit.digest(link))
        dump(self.trials / "CI-ARTIFACTS.json", self.artifacts)
        with self.assertRaises(ValueError):
            self.collect()

    def test_lifecycle_checkpoints_match_actual_trace(self):
        serial = self.trials / "SYSTEMD-CHECKPOINTS.txt"
        serial.write_text(
            serial.read_text().replace("PASS_THREE_SYSTEMD_SERVICES_STOPPED", "incomplete")
        )
        self.service["serial_checkpoints_sha256"] = audit.digest(serial)
        dump(self.trials / "SERVICES.json", self.service)
        with self.assertRaises(ValueError):
            self.collect()

    def test_debian_requires_separate_older_release_and_successful_restore(self):
        for old, new in (("0.76.4-1~deb12", "0.77-1~deb12"), ("0.77-1~deb12", "0.78-1~deb12")):
            with self.subTest(candidate=new):
                self.check_debian_upgrade(old, new)

    def check_debian_upgrade(self, old, new):
        metadata = dict(
            self.metadata,
            platform="debian12-i386",
            version=new,
            packages=packages("debian12-i386", new),
        )
        cert = {
            "previous_version": old,
            "previous_source_sha": OLD_SHA,
            "supported_package_lifecycle": list(audit.SERVICES),
            "trials": {},
        }
        for scenario in ("fresh", "upgrade"):
            stages = list(audit.DEB_STAGES)
            rec = {
                "schema": 1,
                "scenario": scenario,
                "result": "passed",
                "source_sha": SHA,
                "pid1": "systemd",
                "kernel_arch": "i686",
                "dpkg_arch": "i386",
                "stages_passed": stages,
                "systemd_units": list(audit.SERVICES),
                "service_uids": dict(zip(audit.SERVICES, [100, 101, 102])),
                "versions": {"new": new},
                "packages": {"new": metadata["packages"]},
                "old_candidate_sha": None,
                "log_sha256": "7" * 64,
                "guest_systemd_record": ["linux i686 GNU/Linux 32 252 systemd"],
                "bookworm_policy_denials": [["new", "3.0.8-3"]],
            }
            if scenario == "upgrade":
                rec["old_candidate_sha"] = OLD_SHA
                rec["versions"]["old"] = old
                rec["packages"]["old"] = packages("debian12-i386", old)
                rec["bookworm_policy_denials"].insert(0, ["old", "3.0.8-3"])
                stages.insert(3, "version-upgrade-and-retention")
            path = self.trials / (scenario.upper() + ".json")
            dump(path, rec)
            cert["trials"][scenario] = {
                "receipt_sha256": audit.digest(path),
                "stages": stages,
                "console_sha256": rec["log_sha256"],
                "pid1": rec["guest_systemd_record"],
                "policy_apt_solver_denials": rec["bookworm_policy_denials"],
            }
        scope = audit.debian_trials(self.trials, cert, metadata)
        self.assertIn("not-supported", scope["apparmor"])
        with self.assertRaises(ValueError):
            audit.debian_trials(self.trials, dict(cert, previous_version=new), metadata)
        rec["stages_passed"].remove("logical-restore-and-readback")
        dump(path, rec)
        cert["trials"]["upgrade"]["receipt_sha256"] = audit.digest(path)
        with self.assertRaises(ValueError):
            audit.debian_trials(self.trials, cert, metadata)

    def freebsd_service_record(self, candidate, package, metadata):
        service = {
            "target": "freebsd14-i386",
            "source_sha": SHA,
            "abi": "FreeBSD:14:i386",
            "userland": candidate["os_version"],
            "candidate_version": "0.77",
            "prior_version": "0.76.4",
            "prior_source": OLD_SHA,
            "old_pkg_sha256": "5" * 64,
            "candidate_artifact_digest": package["sha256"],
            "candidate_pkg_sha256": metadata["packages"]["liner-notes"]["sha256"],
            "directory_modes": dict.fromkeys(audit.SERVICES, "0o700"),
            "preserved_protected_dirs": {
                s: {"uid": i, "gid": i, "mode": "0700", "marker_hash_retained": True}
                for i, s in enumerate(audit.SERVICES, 100)
            },
        }
        for check in (
            "prior_was_i386_candidate",
            "clean_candidate_pkg_add_then_login_post_read",
            "services_via_packaged_rc",
            "runtime_nonroot",
            "roles_distinct",
            "private_directory_modes_passed",
            "pkg_add_upgrade_delete_reinstall",
            "maintainer_scripts",
            "old_member_article_mail_retained",
            "candidate_article_post_read_restart",
            "post_delete_config_db_and_data_retained",
            "retained_presecured_role_dirs_and_sentinels",
            "ordinary_pkg_add_post_and_read",
            "final_reinstall_readback",
            "sqlite_integrity_check",
            "cross_arch_link_passed",
            "host_jails_mounts_returned_to_initial_state",
            "host_pkg_inventory_unchanged",
            "vm_lease_released",
        ):
            service[check] = True
        return service

    def freebsd_link_record(self, candidate):
        link = {
            "source_sha": SHA,
            "cleanup": True,
            "freebsd_i386": {
                "machine": "i386",
                "os": "FreeBSD " + candidate["os_version"],
                "elf_class": 1,
                "python_pointer_bits": 32,
                "signed_reply_from_amd64": True,
                "post_while_peer_stopped_then_reply": True,
                "source_sha": SHA,
                "peer_certificate_pinned": True,
                "separate_daemon": True,
                "runtime_sha256": "6" * 64,
                "independently_verified_ed25519_peer_events": 2,
            },
            "linux_amd64": {
                "machine": "x86_64",
                "elf_class": 2,
                "python_pointer_bits": 64,
                "signed_parent_from_i386": True,
                "outage_resync_confirmed": True,
                "source_sha": SHA,
                "peer_certificate_pinned": True,
                "separate_daemon": True,
                "runtime_sha256": "7" * 64,
                "independently_verified_ed25519_peer_events": 4,
            },
        }
        return link

    def test_freebsd_requires_recovery_and_actual_signed_cross_arch_traffic(self):
        package = {"id": 17, "sha256": "3" * 64}
        metadata = {
            "version": "0.77",
            "source_sha": SHA,
            "packages": {"liner-notes": {"sha256": "4" * 64}},
        }
        candidate = {"os_version": "14.5-RELEASE-p5"}
        service = self.freebsd_service_record(candidate, package, metadata)
        link = self.freebsd_link_record(candidate)
        path = self.trials / "SIGNED-LINK.json"
        dump(path, link)
        scope = audit.freebsd_trials(self.trials, service, metadata, candidate, package)
        self.assertEqual(scope["upgrade_from"], "0.76.4")
        new = dict(metadata, version="0.78")
        receipt = dict(service, candidate_version="0.78")
        with self.assertRaises(ValueError):
            audit.freebsd_trials(self.trials, receipt, new, candidate, package)
        receipt["prior_version"] = "0.77"
        self.assertEqual(
            audit.freebsd_trials(self.trials, receipt, new, candidate, package)["upgrade_from"],
            "0.77",
        )
        self.assertEqual(scope["elf32_sha256"], link["freebsd_i386"]["runtime_sha256"])
        link["linux_amd64"]["outage_resync_confirmed"] = False
        dump(path, link)
        with self.assertRaises(ValueError):
            audit.freebsd_trials(self.trials, service, metadata, candidate, package)
        link["linux_amd64"]["outage_resync_confirmed"] = True
        dump(path, link)
        service["final_reinstall_readback"] = False
        with self.assertRaises(ValueError):
            audit.freebsd_trials(self.trials, service, metadata, candidate, package)


if __name__ == "__main__":
    unittest.main()
