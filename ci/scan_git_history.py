"""Run Gitleaks on the complete history of the checked-out commit; emit counts only."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile


SOURCE_LOCK = "docs/development/manual-consolidation/source-lock.json"
EXCEPTIONS = Path(__file__).with_name("history-scan-reviewed.txt")
FINDINGS = 37


def git(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args], stderr=subprocess.DEVNULL)


def verified_source_hash(repo, row):
    if row["File"] != SOURCE_LOCK or row["RuleID"] != "generic-api-key":
        return False
    commit = row["Commit"]
    line = row["StartLine"]
    if not re.fullmatch(r"[a-f0-9]{40}", commit) or line < 1 or line != row["EndLine"]:
        return False
    lock = f"{commit}:{SOURCE_LOCK}"
    if int(git(repo, "cat-file", "-s", lock)) > 1024 * 1024:
        return False
    lines = git(repo, "cat-file", "blob", lock).splitlines()
    if line > len(lines):
        return False
    match = re.fullmatch(
        rb' *"((?:src|scripts|tests)/[a-zA-Z0-9_./-]+\.(?:c|h|py))": "([a-f0-9]{64})",? *',
        lines[line - 1],
    )
    if not match:
        return False
    path = match[1].decode("ascii")
    if any(part in ("", ".", "..") for part in path.split("/")):
        return False
    with subprocess.Popen(
        ["git", "-C", str(repo), "cat-file", "blob", f"{commit}:{path}"],
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
    ) as proc:
        digest = hashlib.file_digest(proc.stdout, "sha256").hexdigest()
        return proc.wait() == 0 and digest == match[2].decode("ascii")


def scan(repo, executable):
    if git(repo, "rev-parse", "--is-shallow-repository").strip() != b"false":
        raise ValueError("full checkout required")
    reachable = int(git(repo, "rev-list", "--count", "HEAD"))
    reviewed = set(EXCEPTIONS.read_text(encoding="ascii").splitlines())
    with tempfile.TemporaryDirectory(prefix="ln-history-") as tmp:
        tmp = Path(tmp)
        config, ignore, report = tmp / "config.toml", tmp / "empty.ignore", tmp / "report.json"
        config.write_text("[extend]\nuseDefault = true\n", encoding="ascii")
        ignore.touch()
        result = subprocess.run(
            [
                executable,
                "git",
                "--redact=100",
                "--no-banner",
                "--no-color",
                "--config",
                str(config),
                "--gitleaks-ignore-path",
                str(ignore),
                "--ignore-gitleaks-allow",
                "--exit-code",
                str(FINDINGS),
                "--log-opts=--full-history --diff-merges=remerge --no-ext-diff --no-textconv HEAD",
                "--report-format=json",
                "--report-path",
                str(report),
                ".",
            ],
            cwd=repo,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        measured = re.search(rb"\bINF (\d+) commits? scanned\.", result.stderr)
        if result.returncode not in (0, FINDINGS) or not measured or not int(measured[1]):
            raise ValueError("history scanner did not complete")
        rows = json.loads(report.read_bytes())
        if not isinstance(rows, list) or bool(rows) != (result.returncode == FINDINGS):
            raise ValueError("history scanner returned inconsistent results")
        digests = 0
        historical = 0
        for row in rows:
            if row["Fingerprint"] in reviewed:
                historical += 1
            elif verified_source_hash(repo, row):
                digests += 1
        remaining = len(rows) - digests - historical
        print(
            f"reachable={reachable} scanned={int(measured[1])} detections={len(rows)} "
            f"source_digests={digests} historical={historical} unreviewed={remaining}"
        )
        return int(bool(remaining))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--gitleaks", default="gitleaks")
    cli.add_argument("--repo", type=Path, default=Path.cwd())
    args = cli.parse_args()
    try:
        outcome = scan(args.repo, args.gitleaks)
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError):
        raise SystemExit(
            "History scan incomplete. Check the tool, full checkout and private local report."
        ) from None
    raise SystemExit(outcome)
