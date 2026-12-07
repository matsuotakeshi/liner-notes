"""Validate independent native CI results and collect the deployment receipt."""
import json
from pathlib import Path
import sys

BASE_TARGETS = ("freebsd", "rocky", "debian13")
SUITES = {
    **dict.fromkeys((*BASE_TARGETS, "solaris"), "core"),
    **dict.fromkeys(("freebsd14-i386", "debian12-i386", "opensuse-i586"), "x86-core"),
}


def collect(root, sha):
    expected = {f"native-ci-os-{target}" for target in SUITES}
    if {entry.name for entry in root.iterdir()} != expected:
        raise ValueError("Native evidence is missing or contains an unexpected OS")
    results = {}
    for target, suite in SUITES.items():
        receipt = json.loads((root / f"native-ci-os-{target}" / "results.json").read_text())
        rows = receipt.get("results")
        if (receipt.get("ok") is not True or receipt.get("suite") != suite
                or receipt.get("source_sha") != sha or receipt.get("targets") != [target]
                or not isinstance(rows, list) or len(rows) != 1):
            raise ValueError(f"Invalid native evidence for {target}")
        row = rows[0]
        if (row.get("target"), row.get("suite"), row.get("source_sha"), row.get("status")) != (
                target, suite, sha, "passed"):
            raise ValueError(f"Mismatched native evidence for {target}")
        results[target] = row

    # Keep the existing exact-SHA deployment verifier's three-OS contract.
    return {"ok": True, "suite": "core", "source_sha": sha, "targets": list(BASE_TARGETS),
            "results": [results[target] for target in BASE_TARGETS]}


if __name__ == "__main__":
    root = Path(sys.argv[1])
    receipt = collect(root, sys.argv[2])
    (root / "results.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf8")
