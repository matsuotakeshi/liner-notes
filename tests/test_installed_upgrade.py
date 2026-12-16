"""Exercise the installed programs on either side of real package transactions."""

from contextlib import redirect_stdout
import json
import os
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_previous_release import MODES, check_rollback, digest, hashes, seed, upgrade


def stage(action, mode, root, release):
    work = root / mode
    record = work / "snapshot.json"
    if action == "seed":
        work.mkdir(mode=0o700)
        state = seed(release, work, mode)
        record.write_text(json.dumps(state), encoding="utf8")
        checks = ["pending", "login_denied"]
    else:
        state = json.loads(record.read_bytes())
        assert digest(work / "before.tar.gz") == state["frozen"]
        assert hashes(work / "old") == state["saved"]
        if action == "upgrade":
            upgrade(release, work, mode)
            checks = [
                "pending",
                "login_denied",
                "approved",
                "mmm",
                "next_id",
                "restored_profile",
                "review_denied",
                "mash",
            ]
        else:
            check_rollback(release, work, mode, **state)
            checks = [
                "pending",
                "login_denied",
                "original_unchanged",
                "rollback_next_id",
                "rollback_relogin",
                "candidate_unchanged",
            ]
    print("Installed station PASS", action, mode, flush=True)
    return checks


def receipt(action, root, release):
    if not __debug__ or not os.geteuid() or action not in ("seed", "upgrade", "rollback"):
        raise ValueError("Expected an unprivileged package rehearsal stage")
    with redirect_stdout(sys.stderr):
        results = {mode: stage(action, mode, root, release) for mode in MODES}
    return json.dumps({"stage": action, "checks": results})


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("Expected a single rehearsal stage")
    if sys.platform.startswith("freebsd"):
        import subprocess

        if (
            not sys.flags.isolated
            or Path(__file__).resolve() != Path("/ci/source/tests/test_installed_upgrade.py")
            or subprocess.check_output(["/sbin/sysctl", "-n", "security.jail.jailed"]).strip()
            != b"1"
            or subprocess.check_output(["/bin/hostname"]).strip() != b"liner-ci.invalid"
        ):
            raise SystemExit("Expected the disposable FreeBSD upgrade jail")
        root, prefix = Path("/ci/registration"), Path("/usr/local")
    elif Path("/.dockerenv").is_file() and os.environ.get("CI_PREVIOUS_PACKAGE") == "1":
        root, prefix = Path("/var/lib/liner-notes/package-rehearsal"), Path("/usr")
    else:
        raise SystemExit("Expected a disposable package rehearsal")
    os.chdir(root)
    print(receipt(sys.argv[1], root, prefix))
