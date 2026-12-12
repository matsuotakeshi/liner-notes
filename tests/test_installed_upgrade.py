"""Exercise the installed programs on either side of real package transactions."""
import json
import os
from pathlib import Path
import sys

from test_previous_release import MODES, check_rollback, digest, hashes, seed, upgrade

ROOT = Path("/var/lib/liner-notes/package-rehearsal")
PREFIX = Path("/usr")


def stage(action, mode):
    work = ROOT / mode
    record = work / "snapshot.json"
    if action == "seed":
        work.mkdir(mode=0o700)
        state = seed(PREFIX, work, mode)
        record.write_text(json.dumps(state), encoding="utf8")
    else:
        state = json.loads(record.read_bytes())
        assert digest(work / "before.tar.gz") == state["frozen"]
        assert hashes(work / "old") == state["saved"]
        if action == "upgrade":
            upgrade(PREFIX, work, mode)
        else:
            check_rollback(PREFIX, work, mode, **state)
    print("Installed station PASS", action, mode, flush=True)


if __name__ == "__main__":
    if (not __debug__ or not os.geteuid() or not Path("/.dockerenv").is_file()
            or os.environ.get("CI_PREVIOUS_PACKAGE") != "1"
            or sys.argv[1:] not in (["seed"], ["upgrade"], ["rollback"])):
        raise SystemExit("Expected an unprivileged disposable package rehearsal stage")
    os.chdir(ROOT)
    for storage in MODES:
        stage(sys.argv[1], storage)
