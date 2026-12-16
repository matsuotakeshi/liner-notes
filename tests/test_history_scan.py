"""Exercise the real scanner with a synthetic value in an offline, transient Git repo."""

import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile


CHECK = Path(__file__).resolve().parents[1] / "ci" / "scan_git_history.py"


def expect(repo, tool, status):
    result = subprocess.run(
        [sys.executable, str(CHECK), "--gitleaks", tool, "--repo", str(repo)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    summary = re.fullmatch(
        rb"reachable=(\d+) scanned=(\d+) detections=(\d+) source_digests=(\d+) "
        rb"historical=(\d+) unreviewed=(\d+)\s*",
        result.stdout,
    )
    if result.returncode != status or summary is None or result.stderr:
        raise AssertionError("unexpected scanner exit or output format")
    return tuple(map(int, summary.groups()))


def main(tool):
    with tempfile.TemporaryDirectory() as tmp:
        repo = Path(tmp)

        def git(*args):
            subprocess.run(
                [
                    "git",
                    "-C",
                    str(repo),
                    "-c",
                    "user.name=CI",
                    "-c",
                    "user.email=ci@example.invalid",
                    "-c",
                    "commit.gpgsign=false",
                    "-c",
                    "core.autocrlf=false",
                    *args,
                ],
                check=True,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )

        def commit(message):
            git("add", ".")
            git("commit", "-qm", message)

        git("init", "-q")
        key = "src/authentication_core.c"
        source = repo / key
        source.parent.mkdir()
        source.write_bytes(b"int fixture(void) { return 7; }\n")
        lock = repo / "docs/development/manual-consolidation/source-lock.json"
        lock.parent.mkdir(parents=True)
        digest = hashlib.sha256(source.read_bytes()).hexdigest()
        lock.write_bytes(json.dumps({key: digest}, indent=2).encode("ascii"))
        commit("Record a verified source checksum")
        assert expect(repo, tool, 0) == (1, 1, 1, 1, 0, 0)

        wrong = hashlib.sha256(b"a different test file").hexdigest()
        lock.write_bytes(json.dumps({key: wrong}, indent=2).encode("ascii"))
        note = repo / "example.cfg"
        # Constructed locally with no issuing service or account.
        synthetic = "gh" + "p_" + hashlib.sha256(b"offline scanner fixture").hexdigest()[:36]
        note.write_bytes(("value=" + synthetic + "\n").encode("ascii"))
        commit("Add synthetic detector inputs")
        note.unlink()
        commit("Remove obsolete fixture")
        reachable, scanned, total, valid, ignored, pending = expect(repo, tool, 1)
        assert (reachable, scanned, valid, ignored) == (3, 2, 1, 0)
        assert total >= 3 and pending >= 2
    print("Verified source digest, mismatch, removed synthetic finding and count-only output")


if __name__ == "__main__":
    main(sys.argv[1])
