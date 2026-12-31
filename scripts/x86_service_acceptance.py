"""Correlate reviewed isolated service trials with an exact 32-bit package CI run.

The caller authenticates the CI metadata and the supplemental evidence bundle.
All filenames here are fixed. Values in a JSON document are never treated as
local paths, URLs or commands.
"""

import hashlib
import json
import re
import zipfile
from datetime import datetime
from pathlib import Path

from release_manifest import schema


PLATFORMS = {
    "freebsd14-i386": ("freebsd14-i386", "i386", r"14\.\d+-RELEASE(?:-p\d+)?"),
    "debian12-i386": ("debian12-i386", "i386", r"Debian GNU/Linux 12(?: \(bookworm\))? \(12\)"),
    "opensuse-tumbleweed-i586": ("opensuse-i586", "i586", r"openSUSE Tumbleweed \(20\d{6}\)"),
}
# The job checked for success must also be the producer of the installed link evidence.
LINUX_TRANSACTIONS = {
    "debian12-i386": (
        "debian-transactions",
        "Exercise APT and retained data inside a disposable i386 container",
    ),
    "opensuse-i586": (
        "opensuse-transactions",
        "Install the candidate RPMs and exercise real i586 and amd64 link peers",
    ),
}
COMMON = ("elf32", "dependencies", "make-check")
SERVICES = ("liner-notes", "liner-notes-web", "liner-notes-link")
DEB_STAGES = (
    "fresh-install",
    "nonroot-service-start-stop-and-seed",
    "logical-backup",
    "same-version-reinstall",
    "remove-and-retention",
    "re-add-and-readback",
    "logical-restore-and-readback",
    "support-files-restored",
)
SUSE_STEPS = {
    "PASS_FRESH_ZYPPER_INSTALL": 1,
    "PASS_SYNTHETIC_BBS_REGISTRATION_AND_POST": 1,
    "PASS_THREE_ACTUAL_SYSTEMD_SERVICES_AND_PERSISTED_ARTICLE": 3,
    "PASS_THREE_SYSTEMD_SERVICES_STOPPED": 3,
    "PASS_SAME_VERSION_ZYPPER_REINSTALL_AND_HASH_PRESERVATION": 1,
    "PASS_REMOVAL_AND_HASH_PRESERVATION": 1,
    "PASS_POST_REMOVAL_REINSTALL_ACCOUNTS_CONFIG_AND_DATA": 1,
    "LN_SYSTEMD_I586_RPM_SERVICES_REINSTALL_REMOVE_RESTORE=passed": 1,
    "LN_LOCAL_STATUS=0": 1,
}
JSON_LIMIT = 2 * 1024 * 1024


def require(ok, message):
    if not ok:
        raise ValueError("32-bit service acceptance: " + message)


def fields(record, **expected):
    for key, value in expected.items():
        require(
            key in record and type(record[key]) is type(value) and record[key] == value,
            "mismatched " + key,
        )


def file_at(folder, name, maximum):
    path = folder / name
    require(
        not path.is_symlink() and path.is_file() and 0 < path.stat().st_size <= maximum,
        "missing, linked or oversized " + name,
    )
    return path


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def object_pairs(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, "duplicate JSON key")
        result[key] = value
    return result


def document(raw):
    parsed = json.loads(raw, object_pairs_hook=object_pairs)
    require(isinstance(parsed, dict), "expected JSON object")
    return parsed


def read(folder, name):
    return document(file_at(folder, name, JSON_LIMIT).read_bytes())


def member(archive, name, maximum):
    matches = [entry for entry in archive.infolist() if entry.filename == name]
    require(len(matches) == 1 and 0 < matches[0].file_size <= maximum, "invalid archived " + name)
    return archive.read(matches[0])


def select(rows, name):
    matches = [row for row in rows if row.get("name") == name]
    require(len(matches) == 1, "missing or ambiguous " + name)
    return matches[0]


def official_run(folder, sha, slug):
    run = read(folder, "CI-RUN.json")
    fields(
        run,
        path=".github/workflows/x86-package.yml",
        display_title="32-bit Package CI (package / all)",
        head_sha=sha,
        head_branch="main",
        event="workflow_dispatch",
        status="completed",
        conclusion="success",
    )
    repo = "matsuotakeshi/liner-notes"
    fields(run["repository"], full_name=repo)
    fields(run["head_repository"], id=run["repository"]["id"], full_name=repo)
    jobs = read(folder, "CI-JOBS.json")["jobs"]
    expected = {
        "packages": "Run on each selected guest",
        "sqlite-readback": "Reopen the returned databases with the same source on amd64",
    }
    if slug in LINUX_TRANSACTIONS:
        job_name, required_step = LINUX_TRANSACTIONS[slug]
        expected[job_name] = required_step
    passed = {}
    for name, step in expected.items():
        job = select(jobs, name)
        fields(
            job,
            head_sha=sha,
            head_branch="main",
            run_id=run["id"],
            run_attempt=run["run_attempt"],
            conclusion="success",
            status="completed",
        )
        fields(select(job["steps"], step), status="completed", conclusion="success")
        passed[name] = job
    return run, passed


def official_artifact(folder, path, name, run, producer):
    item = select(read(folder, "CI-ARTIFACTS.json")["artifacts"], name)
    fields(
        item["workflow_run"],
        id=run["id"],
        head_sha=run["head_sha"],
        head_branch="main",
        repository_id=run["repository"]["id"],
        head_repository_id=run["repository"]["id"],
    )
    # The artifacts API identifies the run, not the attempt. A rerun may retain
    # artifacts from an earlier attempt. Check creation within this job's lifetime.
    created = datetime.fromisoformat(item["created_at"])
    started = datetime.fromisoformat(producer["started_at"])
    finished = datetime.fromisoformat(producer["completed_at"])
    require(
        all(t.tzinfo is not None for t in (created, started, finished))
        and started <= created <= finished,
        "artifact is outside the producing job attempt",
    )
    sha = digest(path)
    fields(item, size_in_bytes=path.stat().st_size, digest="sha256:" + sha)
    return {
        "id": item["id"],
        "name": name,
        "sha256": sha,
        "producing_job_id": producer["id"],
        "run_attempt": producer["run_attempt"],
    }


def candidate_report(folder, metadata):
    with zipfile.ZipFile(file_at(folder, "PACKAGE.zip", 256 * 1024 * 1024)) as archive:
        require(
            document(member(archive, "RELEASE-MANIFEST.json", JSON_LIMIT)) == metadata,
            "archived manifest differs from the verified package manifest",
        )
        raw = member(archive, "X86-CANDIDATE.json", JSON_LIMIT)
        require(
            raw == file_at(folder, "X86-CANDIDATE.json", JSON_LIMIT).read_bytes(),
            "candidate inspection differs from official artifact",
        )
        sqlite = file_at(folder, "sqlite-roundtrip.tar.gz", 32 * 1024 * 1024)
        require(
            member(archive, sqlite.name, 32 * 1024 * 1024) == sqlite.read_bytes(),
            "database fixture differs from official artifact",
        )
    return document(raw), digest(sqlite)


def _check_installed_link(link, metadata, candidate, slug):
    relevant = {k: metadata["packages"][k]["sha256"] for k in ("liner-notes", "liner-notes-link")}
    fields(
        link,
        schema=1,
        platform=metadata["platform"],
        source_sha=metadata["source_sha"],
        version=metadata["version"],
        packages=relevant,
        native_os_version=candidate["os_version"],
        link_cli="/usr/bin/liner-notes-link",
        checks={"cross-arch-link": "passed"},
    )
    require(
        all(re.fullmatch("[a-f0-9]{64}", link[k]) for k in ("elf32_sha256", "elf64_sha256"))
        and link["elf32_sha256"] != link["elf64_sha256"],
        "invalid link executable identity",
    )
    pattern = "12" if slug == "debian12-i386" else r"20\d{6}"
    require(re.fullmatch(pattern, link["link_test_os_id"]), "unexpected installed-link test OS")


def linux_link(folder, metadata, candidate, slug, run, producer):
    path = file_at(folder, "X86-LINK.zip", JSON_LIMIT)
    art = official_artifact(folder, path, "liner-notes-" + slug + "-installed-link", run, producer)
    with zipfile.ZipFile(path) as archive:
        link = document(member(archive, "X86-LINK.json", JSON_LIMIT))
    _check_installed_link(link, metadata, candidate, slug)
    return {
        **art,
        "test_os": link["link_test_os_id"],
        "elf32_sha256": link["elf32_sha256"],
        "elf64_sha256": link["elf64_sha256"],
    }


def _debian_upgrade_baseline(cert, metadata):
    prior = cert["previous_source_sha"]
    require(
        re.fullmatch("[a-f0-9]{40}", prior) and prior != metadata["source_sha"],
        "invalid prior Debian source",
    )
    old = cert["previous_version"]
    require(
        (old.split("-", 1)[0], metadata["version"].split("-", 1)[0])
        in (("0.76.4", "0.77"), ("0.77", "0.78")),
        "unexpected Debian upgrade",
    )
    return prior, old


def _check_previous_debs(record, metadata, old, prior):
    fields(record["versions"], old=old)
    fields(record, old_candidate_sha=prior)
    prior_manifest = dict(
        metadata, version=old, source_sha=prior, packages=record["packages"]["old"]
    )
    schema(prior_manifest)
    previous_packages = {k: v["sha256"] for k, v in prior_manifest["packages"].items()}
    require(
        all(h != metadata["packages"][role]["sha256"] for role, h in previous_packages.items()),
        "old Debian package equals current package",
    )
    return previous_packages


def _check_debian_install(record, metadata, name, stages):
    fields(
        record,
        schema=1,
        result="passed",
        source_sha=metadata["source_sha"],
        scenario=name,
        pid1="systemd",
        kernel_arch="i686",
        dpkg_arch="i386",
        stages_passed=stages,
        systemd_units=list(SERVICES),
    )
    fields(record["versions"], new=metadata["version"])
    fields(record["packages"], new=metadata["packages"])


def _check_debian_host(record, expected_roles, name):
    uids = record["service_uids"]
    require(
        set(uids) == expected_roles
        and all(type(v) is int and v > 0 for v in uids.values())
        and len(set(uids.values())) == len(expected_roles),
        "non-distinct or root Debian service user",
    )
    require(
        record["guest_systemd_record"]
        and all(
            " i686 GNU/Linux 32 " in line and line.endswith(" systemd")
            for line in record["guest_systemd_record"]
        ),
        "missing 32-bit systemd PID 1 evidence",
    )
    labels = ["new"] if name == "fresh" else ["old", "new"]
    denials = record["bookworm_policy_denials"]
    require(
        [entry[0] for entry in denials] == labels
        and all(re.fullmatch(r"3\.\d+[\w.+~-]*", r[1]) for r in denials),
        "missing actual optional AppArmor dependency rejection",
    )


def debian_trials(folder, cert, metadata):
    expected_roles = set(SERVICES)
    require(
        set(cert["supported_package_lifecycle"]) == expected_roles,
        "unexpected Debian service coverage",
    )
    prior, old = _debian_upgrade_baseline(cert, metadata)
    previous_packages = {}
    for name in ("fresh", "upgrade"):
        stages = list(DEB_STAGES)
        tests = cert["trials"][name]
        path = file_at(folder, name.upper() + ".json", JSON_LIMIT)
        record = document(path.read_bytes())
        if name == "upgrade":
            stages.insert(3, "version-upgrade-and-retention")
            previous_packages = _check_previous_debs(record, metadata, old, prior)
        else:
            fields(record, old_candidate_sha=None)
        _check_debian_install(record, metadata, name, stages)
        fields(
            tests,
            receipt_sha256=digest(path),
            stages=stages,
            console_sha256=record["log_sha256"],
            pid1=record["guest_systemd_record"],
            policy_apt_solver_denials=record["bookworm_policy_denials"],
        )
        _check_debian_host(record, expected_roles, name)
    return {
        "upgrade_from": old,
        "previous_source_sha": prior,
        "previous_packages": previous_packages,
        "services": list(SERVICES),
        "apparmor": "not-supported-by-bookworm-standard-parser",
        "restore": "logical-backup-restored-and-read-back",
    }


def suse_trials(folder, cert, candidate):
    trace = file_at(folder, "SYSTEMD-CHECKPOINTS.txt", JSON_LIMIT)
    lines = trace.read_text(encoding="utf-8").splitlines()
    fields(cert, serial_checkpoints_sha256=digest(trace), checkpoints=SUSE_STEPS)
    require(
        all(lines.count(k) == count for k, count in SUSE_STEPS.items()),
        "openSUSE systemd checkpoints differ",
    )
    release = candidate["version"].split("-", 1)[0]
    require(
        release in ("0.77", "0.78")
        and "source SHA: " + candidate["source_sha"] in lines
        and f"0.76.4 to {release} upgrade: unverified; no previously installed baseline" in lines,
        "openSUSE trial lacks its source or its unverified upgrade declaration",
    )
    version = [line for line in lines if re.fullmatch(r'VERSION_ID="20\d{6}"', line)]
    require(
        len(version) == 1
        and version[0] in cert["guest_environment"]
        and all(line in lines for line in cert["guest_environment"])
        and any(line.startswith("systemd ") for line in lines)
        and any(" i686 " in line for line in lines),
        "missing openSUSE service test OS",
    )
    return {
        "upgrade_from": "0.76.4",
        "services": list(SERVICES),
        "service_test_snapshot": version[0][12:-1],
        "apparmor": "package-installation-only",
        "restore": "re-add-and-data-readback",
    }


def _check_freebsd_lifecycle(service, metadata):
    for key in (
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
        fields(service, **{key: True})
    require(
        re.fullmatch("[0-9a-f]{40}", service["prior_source"])
        and service["prior_source"] != metadata["source_sha"]
        and re.fullmatch("[0-9a-f]{64}", service["old_pkg_sha256"])
        and service["old_pkg_sha256"] != service["candidate_pkg_sha256"],
        "invalid previous FreeBSD candidate identity",
    )


def _check_preserved_directories(service):
    dirs = service["preserved_protected_dirs"]
    require(
        set(dirs) == set(SERVICES)
        and len({row["uid"] for row in dirs.values()}) == 3
        and all(
            row["uid"] > 0
            and row["gid"] > 0
            and row["mode"] == "0700"
            and row["marker_hash_retained"] is True
            for row in dirs.values()
        ),
        "FreeBSD account/permission evidence",
    )
    fields(service, directory_modes=dict.fromkeys(SERVICES, "0o700"))


def _check_freebsd_link(folder, service, metadata):
    link = read(folder, "SIGNED-LINK.json")
    fields(link, source_sha=metadata["source_sha"], cleanup=True)
    local, peer = link["freebsd_i386"], link["linux_amd64"]
    fields(
        local,
        machine="i386",
        os="FreeBSD " + service["userland"],
        elf_class=1,
        python_pointer_bits=32,
        signed_reply_from_amd64=True,
        post_while_peer_stopped_then_reply=True,
    )
    fields(
        peer,
        machine="x86_64",
        elf_class=2,
        python_pointer_bits=64,
        signed_parent_from_i386=True,
        outage_resync_confirmed=True,
    )
    for end, minimum in ((local, 2), (peer, 4)):
        fields(
            end,
            source_sha=metadata["source_sha"],
            peer_certificate_pinned=True,
            separate_daemon=True,
        )
        require(
            re.fullmatch("[a-f0-9]{64}", end["runtime_sha256"])
            and end["independently_verified_ed25519_peer_events"] >= minimum,
            "FreeBSD peer identity/traffic",
        )
    return local, peer


def freebsd_trials(folder, service, metadata, candidate, package):
    previous = {"0.77": "0.76.4", "0.78": "0.77"}.get(metadata["version"])
    require(previous is not None, "unsupported FreeBSD release")
    fields(
        service,
        target="freebsd14-i386",
        source_sha=metadata["source_sha"],
        abi="FreeBSD:14:i386",
        userland=candidate["os_version"],
        candidate_version=metadata["version"],
        prior_version=previous,
        candidate_artifact_digest=package["sha256"],
        candidate_pkg_sha256=metadata["packages"]["liner-notes"]["sha256"],
    )
    _check_freebsd_lifecycle(service, metadata)
    _check_preserved_directories(service)
    local, peer = _check_freebsd_link(folder, service, metadata)
    return {
        "upgrade_from": service["prior_version"],
        "previous_source_sha": service["prior_source"],
        "previous_packages": {"liner-notes": service["old_pkg_sha256"]},
        "restore": "reinstall-and-data-readback",
        "services": ["liner-notes"],
        "elf32_sha256": local["runtime_sha256"],
        "elf64_sha256": peer["runtime_sha256"],
    }


def _check_linux_candidate(service, metadata, source_sha, platform):
    fields(
        service,
        result="passed",
        source_sha=source_sha,
        platform=platform,
        version=metadata["version"],
        package_version_and_checksums=metadata,
    )


def _check_linux_producer(service, source_sha, run, jobs, package):
    fields(
        service["ci"],
        source_sha=source_sha,
        ci_run_id=run["id"],
        producing_job_id=jobs["packages"]["id"],
        job_conclusion="success",
        artifact_id=package["id"],
        artifact_sha256=package["sha256"],
    )


def _acceptance_checks(slug):
    checks = dict.fromkeys(
        (
            *COMMON,
            "sqlite-roundtrip",
            "cross-arch-link",
            "service-lifecycle",
            "reinstall",
            "remove",
            "restore",
        ),
        "passed",
    )
    checks["upgrade"] = "unverified" if slug == "opensuse-i586" else "passed"
    return checks


def _check_candidate_identity(candidate, metadata, platform, source_sha):
    _, arch, os_version = PLATFORMS[platform]
    fields(
        candidate,
        source_sha=source_sha,
        platform=platform,
        architecture=arch,
        version=metadata["version"],
    )
    require(re.fullmatch(os_version, candidate["os_version"]), "incorrect native OS version")
    fields(candidate["checks"], **dict.fromkeys(COMMON, "passed"))


def collect_acceptance(folder, candidate_folder, platform, source_sha, metadata):
    """Build a receipt, or reject inconsistent evidence. Never promote a missing trial."""
    folder, candidate_folder = Path(folder), Path(candidate_folder)
    require(
        all(p.is_dir() and not p.is_symlink() for p in (folder, candidate_folder)),
        "unsafe evidence directory",
    )
    require(
        platform in PLATFORMS and re.fullmatch("[a-f0-9]{40}", source_sha),
        "invalid platform or source",
    )
    slug, arch, _ = PLATFORMS[platform]
    schema(metadata)
    fields(metadata, platform=platform, source_sha=source_sha)
    try:
        run, jobs = official_run(folder, source_sha, slug)
        archive = file_at(candidate_folder, "PACKAGE.zip", 256 * 1024 * 1024)
        package = official_artifact(
            folder, archive, "liner-notes-" + slug + "-packages", run, jobs["packages"]
        )
        candidate, sqlite_digest = candidate_report(candidate_folder, metadata)
        _check_candidate_identity(candidate, metadata, platform, source_sha)
        service = read(folder, "SERVICES.json")
        # Preserve the reviewed service records byte-for-byte. GitHub's API
        # responses include presentation fields and mutable timestamps; record
        # the verified workflow, attempt, job and artifact identities instead.
        inputs = ["SERVICES.json"]
        if platform == "freebsd14-i386":
            inputs.append("SIGNED-LINK.json")
            scope = freebsd_trials(folder, service, metadata, candidate, package)
        else:
            _check_linux_candidate(service, metadata, source_sha, platform)
            _check_linux_producer(service, source_sha, run, jobs, package)
            if platform == "debian12-i386":
                inputs += ["FRESH.json", "UPGRADE.json"]
                scope = debian_trials(folder, service, metadata)
            else:
                inputs.append("SYSTEMD-CHECKPOINTS.txt")
                scope = suse_trials(folder, service, candidate)
            inputs.append("X86-LINK.zip")
            transaction, _ = LINUX_TRANSACTIONS[slug]
            scope["installed_link"] = linux_link(
                folder, metadata, candidate, slug, run, jobs[transaction]
            )
        checks = _acceptance_checks(slug)
        return {
            "schema": 1,
            "source_sha": source_sha,
            "platform": platform,
            "version": metadata["version"],
            "architecture": arch,
            "os_version": candidate["os_version"],
            "packages": {role: v["sha256"] for role, v in metadata["packages"].items()},
            "checks": checks,
            "scope": scope,
            "package_repository_id": run["repository"]["id"],
            "package_workflow_id": run["workflow_id"],
            "package_workflow_run_id": run["id"],
            "package_workflow_run_attempt": run["run_attempt"],
            "package_artifact": package,
            "jobs": {name: j["id"] for name, j in jobs.items()},
            "sqlite_fixture_sha256": sqlite_digest,
            "evidence_sha256": {name: digest(folder / name) for name in inputs},
        }
    except (KeyError, IndexError, TypeError, zipfile.BadZipFile) as exc:
        raise ValueError("Malformed 32-bit acceptance evidence") from exc
