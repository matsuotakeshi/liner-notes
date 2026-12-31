"""Measure Linux package inputs and carry forward authenticated CI candidates."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import zipfile

from incremental_scope import PACKAGE_PEER, in_domain

ROOT = Path(__file__).resolve().parents[1]
REPO = "matsuotakeshi/liner-notes"
REPOSITORY_ID = 1441461917
WORKFLOWS = {"debian13": "debian-package.yml", "rocky10": "rocky-package.yml"}
MAX_ARCHIVE = 256 * 1024 * 1024
SHA = re.compile(r"[0-9a-f]{40}")
DIGEST = re.compile(r"[0-9a-f]{64}")


def write_json(path, value):
    path.write_text(json.dumps(value, sort_keys=True) + "\n", encoding="utf-8")


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def file_hash(path):
    with path.open("rb") as stream:
        digest = hashlib.sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
        return digest.hexdigest()


def fingerprint(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True).encode("ascii")).hexdigest()


def stage(platform, output):
    """Build from the actual tracked projection plus generated manual files."""
    tracked = (
        subprocess.check_output(["git", "ls-files", "-z"], cwd=ROOT).decode("utf-8").split("\0")
    )
    included = [name for name in tracked if name and not in_domain(name, PACKAGE_PEER[platform])]
    output.mkdir()
    for name in included:
        destination = output / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / name, destination, follow_symlinks=False)
    shutil.copytree(ROOT / "docs/book", output / "docs/book", symlinks=True)
    if platform == "rocky10":
        manual_files = [
            p.relative_to(output).as_posix()
            for p in (output / "docs/book").rglob("*")
            if p.is_file()
        ]
        (output / "SOURCE-MANIFEST").write_text(
            "\n".join(sorted(included + manual_files)) + "\n", encoding="utf-8"
        )


def source_fingerprint(root):
    files = {}
    for path in sorted(root.rglob("*")):
        mode = path.lstat().st_mode
        name = path.relative_to(root).as_posix()
        if stat.S_ISLNK(mode):
            raise ValueError("Package reuse does not follow source symlinks")
        elif stat.S_ISREG(mode):
            files[name] = (stat.S_IMODE(mode), file_hash(path))
        elif not stat.S_ISDIR(mode):
            raise ValueError("Unsupported package source input")
    return fingerprint(files)


def repository_fingerprint(platform):
    if platform == "debian13":
        root = Path("/var/lib/apt/lists")
        paths = [p for p in root.iterdir() if p.is_file() and p.name != "lock"]
    else:
        root = Path("/var/cache")
        paths = [
            path for folder in ("dnf", "libdnf5") for path in (root / folder).rglob("repomd.xml")
        ]
    if not paths:
        raise ValueError("No dependency repository snapshot")
    return fingerprint({p.relative_to(root).as_posix(): file_hash(p) for p in paths})


def snapshot(platform, root, image, output):
    if not re.fullmatch(r"sha256:[0-9a-f]{64}", image):
        raise ValueError("Container image is not content-addressed")
    command = ["dpkg-query", "-W", "-f=${Package}\t${Architecture}\t${Version}\n"]
    if platform == "rocky10":
        command = ["rpm", "-qa", "--qf", "%{NAME}\t%{ARCH}\t%{EPOCHNUM}:%{VERSION}-%{RELEASE}\n"]
    installed = sorted(subprocess.check_output(command, text=True).splitlines())
    if not installed:
        raise ValueError("No installed dependency inventory")
    repository = repository_fingerprint(platform)
    source = source_fingerprint(root)
    key = fingerprint(
        (
            "linux-package-inputs-v1",
            platform,
            image,
            os.uname().machine,
            os.uname().release,
            installed,
            repository,
            source,
        )
    )
    write_json(output, {"key": key, "repository": repository})


def attest(platform, output):
    inputs = read_json(output / ".inputs.json")
    if inputs["repository"] == repository_fingerprint(platform):
        write_json(
            output / "BUILD-INPUTS.json",
            {
                "schema": 1,
                "platform": platform,
                "source_sha": os.environ["SOURCE_SHA"],
                "run_attempt": int(os.environ["RUN_ATTEMPT"]),
                "input_sha256": inputs["key"],
            },
        )


def api(path, stdout=None):
    if os.environ.get("GITHUB_REPOSITORY") != REPO:
        raise ValueError("Reuse is available only in the upstream repository")
    command = ["gh", "api", "repos/" + REPO + "/" + path]
    if stdout is not None:
        subprocess.run(command, stdout=stdout, check=True, timeout=90)
        return None
    return json.loads(subprocess.check_output(command, timeout=30))


def trusted_run(run, workflow_id, sha):
    return (
        run.get("workflow_id") == workflow_id
        and run.get("head_sha") == sha
        and run.get("head_branch") == "main"
        and run.get("event") in {"push", "workflow_dispatch"}
        and run.get("repository", {}).get("id") == REPOSITORY_ID
        and run.get("head_repository", {}).get("id") == REPOSITORY_ID
        and run.get("status") == "completed"
        and run.get("conclusion") == "success"
        and type(run.get("id")) is int
        and run["id"] > 0
        and type(run.get("run_attempt")) is int
        and run["run_attempt"] > 0
    )


def workflow_id(workflow):
    return api(f"actions/workflows/{workflow}")["id"]


def latest_run(workflow, sha):
    if not SHA.fullmatch(sha):
        raise ValueError("Invalid comparison revision")
    identity = workflow_id(workflow)
    listing = api(f"actions/workflows/{workflow}/runs?branch=main&head_sha={sha}&per_page=100")
    candidates = [
        run for run in listing["workflow_runs"] if run.get("event") in {"push", "workflow_dispatch"}
    ]
    if not candidates or listing["total_count"] > 100:
        raise ValueError("No complete prior run evidence")
    run = max(candidates, key=lambda r: (r["run_number"], r["run_attempt"], r["id"]))
    if not trusted_run(run, identity, sha):
        raise ValueError("Latest run is not successful trusted main evidence")
    return run


def artifact_for(run, name):
    listing = api(f'actions/runs/{run["id"]}/artifacts?per_page=100')
    artifacts = [item for item in listing["artifacts"] if item["name"] == name]
    if not artifacts:
        raise FileNotFoundError(name)
    if listing["total_count"] > 100 or len(artifacts) != 1:
        raise ValueError("Ambiguous candidate artifact")
    item = artifacts[0]
    link = item["workflow_run"]
    if (
        item["expired"] is not False
        or not isinstance(item["id"], int)
        or not re.fullmatch(r"sha256:[0-9a-f]{64}", item.get("digest") or "")
        or not 0 < item["size_in_bytes"] <= MAX_ARCHIVE
        or (link.get("id"), link.get("head_sha"), link.get("head_branch"))
        != (run["id"], run["head_sha"], "main")
        or link.get("repository_id") != REPOSITORY_ID
        or link.get("head_repository_id") != REPOSITORY_ID
    ):
        raise ValueError("Missing trusted artifact provenance")
    return item


def extract_artifact(item, output):
    with tempfile.TemporaryFile() as archive:
        api(f'actions/artifacts/{item["id"]}/zip', stdout=archive)
        if archive.tell() != item["size_in_bytes"]:
            raise ValueError("Artifact archive size mismatch")
        archive.seek(0)
        digest = hashlib.sha256()
        for block in iter(lambda: archive.read(1024 * 1024), b""):
            digest.update(block)
        if "sha256:" + digest.hexdigest() != item["digest"]:
            raise ValueError("Artifact archive digest mismatch")
        archive.seek(0)
        with zipfile.ZipFile(archive) as bundle:
            entries = bundle.infolist()
            if (
                len(entries) > 32
                or sum(e.file_size for e in entries) > MAX_ARCHIVE
                or len({e.filename.casefold() for e in entries}) != len(entries)
            ):
                raise ValueError("Unexpected package archive membership")
            for entry in entries:
                if (
                    not re.fullmatch(r"[A-Za-z0-9_.+~-]+", entry.filename)
                    or entry.filename in {".", ".."}
                    or stat.S_IFMT(entry.external_attr >> 16) not in (0, stat.S_IFREG)
                ):
                    raise ValueError("Unsafe package archive entry")
                with bundle.open(entry) as src, (output / entry.filename).open("xb") as dest:
                    shutil.copyfileobj(src, dest)


def verify_package(folder, platform, sha):
    sys.path.insert(0, str(ROOT / "scripts"))
    from verify_release_set import check_build_info, check_sha256sums, verify

    manifest = folder / "RELEASE-MANIFEST.json"
    doc = verify(
        SimpleNamespace(manifest=manifest, source_sha=sha, platform=platform, version=None)
    )
    check_sha256sums(folder, doc)
    check_build_info(folder, sha)
    return doc


def original(run, platform, output):
    item = artifact_for(run, f"liner-notes-{platform}-packages")
    extract_artifact(item, output)
    sha = run["head_sha"]
    verify_package(output, platform, sha)
    attest = read_json(output / "BUILD-INPUTS.json")
    if (
        attest.get("schema"),
        attest.get("platform"),
        attest.get("source_sha"),
        attest.get("run_attempt"),
    ) != (1, platform, sha, run["run_attempt"]) or not DIGEST.fullmatch(
        attest.get("input_sha256", "")
    ):
        raise ValueError("Original package input receipt is invalid")
    return dict(
        platform=platform,
        source_sha=sha,
        run_id=run["id"],
        run_attempt=run["run_attempt"],
        artifact_id=item["id"],
        artifact_digest=item["digest"],
        input_sha256=attest["input_sha256"],
    )


def load_pointer(run, platform):
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        pointer = artifact_for(run, f"incremental-origin-{platform}")
        extract_artifact(pointer, root)
        record = read_json(root / "REUSED.json")
    if (record.get("platform"), record.get("evaluation_sha")) != (platform, run["head_sha"]):
        raise ValueError("Reuse reference is not from the selected revision")
    attempt = record["evaluation_attempt"]
    if type(attempt) is not int or not 0 < attempt <= run["run_attempt"]:
        raise ValueError("Invalid reuse reference attempt")
    if attempt < run["run_attempt"]:
        raise FileNotFoundError("A later package attempt rebuilt the candidate")
    if record.get("evaluation_input_sha256") != record["origin"]["input_sha256"]:
        raise ValueError("Missing or inconsistent re-evaluated build inputs")
    return record["origin"], dict(
        platform=platform,
        source_sha=run["head_sha"],
        run_id=run["id"],
        run_attempt=attempt,
        artifact_id=pointer["id"],
        artifact_digest=pointer["digest"],
        input_sha256=record["evaluation_input_sha256"],
    )


def verified_origin(record, platform, output, sha):
    origin_sha = record["source_sha"]
    if (
        not SHA.fullmatch(origin_sha)
        or not SHA.fullmatch(sha)
        or type(record["run_id"]) is not int
        or subprocess.run(
            ["git", "merge-base", "--is-ancestor", origin_sha, sha], cwd=ROOT
        ).returncode
    ):
        raise ValueError("Candidate origin is not an ancestor")
    run = latest_run(WORKFLOWS[platform], origin_sha)
    if run["id"] != record["run_id"] or original(run, platform, output) != record:
        raise ValueError("Original package evidence changed")
    return record


def previous(platform, base, sha, output):
    run = latest_run(WORKFLOWS[platform], base)
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        try:
            record = original(run, platform, root)
        except FileNotFoundError:
            origin, _ = load_pointer(run, platform)
            record = verified_origin(origin, platform, root, sha)
        else:
            if subprocess.run(
                ["git", "merge-base", "--is-ancestor", base, sha], cwd=ROOT
            ).returncode:
                raise ValueError("Comparison base is not an ancestor")
    write_json(output, record)


def reuse(platform, previous_path, output):
    candidate = read_json(previous_path)
    measured = read_json(output / ".inputs.json")["key"]
    if candidate["platform"] != platform or candidate["input_sha256"] != measured:
        raise ValueError("Package build or dependency inputs changed")
    write_json(
        output / "REUSED.json",
        dict(
            platform=platform,
            evaluation_sha=os.environ["SOURCE_SHA"],
            evaluation_attempt=int(os.environ["RUN_ATTEMPT"]),
            evaluation_input_sha256=measured,
            origin=candidate,
        ),
    )


def collect(platform, sha, output):
    run = latest_run(WORKFLOWS[platform], sha)
    try:
        record, evaluation = load_pointer(run, platform)
    except FileNotFoundError:
        sys.exit(3)
    verified_origin(record, platform, output, sha)
    write_json(output / "VERIFIED-ORIGIN.json", record)
    write_json(output / "REUSE-EVALUATION.json", evaluation)


def native_baseline(sha):
    run = latest_run("multi-os-ci.yml", sha)
    for name in ("native-ci-results", "native-ci-incremental-results"):
        try:
            artifact_for(run, name)
        except FileNotFoundError:
            continue
        return
    raise ValueError("The comparison revision has no usable native evidence")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    for operation, (handler, params) in {
        "stage": (stage, ("platform", "output")),
        "snapshot": (snapshot, ("platform", "root", "image", "output")),
        "attest": (attest, ("platform", "output")),
        "previous": (previous, ("platform", "base", "sha", "output")),
        "reuse": (reuse, ("platform", "previous_path", "output")),
        "collect": (collect, ("platform", "sha", "output")),
        "native-baseline": (native_baseline, ("sha",)),
    }.items():
        command = sub.add_parser(operation)
        command.set_defaults(handler=handler)
        for param in params:
            if param == "platform":
                command.add_argument(param, choices=WORKFLOWS)
            else:
                command.add_argument(
                    param, type=Path if param in {"root", "output", "previous_path"} else str
                )
    args = vars(parser.parse_args())
    operation = args.pop("command")
    handler = args.pop("handler")
    try:
        handler(**args)
    except (
        KeyError,
        TypeError,
        ValueError,
        OSError,
        subprocess.SubprocessError,
        zipfile.BadZipFile,
    ) as exc:
        parser.exit(1, f"{operation}: {exc}\n")


if __name__ == "__main__":
    main()
