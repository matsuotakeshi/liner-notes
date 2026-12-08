"""Validate independent native CI results and collect the deployment receipt."""
import argparse
import json
from pathlib import Path

from fleet_registry import require_complete_release_targets

BASE_TARGETS = ("freebsd", "rocky", "debian13")
SUITES = {
    **dict.fromkeys((*BASE_TARGETS, "solaris"), "core"),
    **dict.fromkeys(("freebsd14-i386", "debian12-i386", "opensuse-i586"), "x86-core"),
}


EXTRA_RELEASE_SUITES = {
    **dict.fromkeys(("debian12", "ubuntu"), "core"),
    **dict.fromkeys(("freebsd14", "netbsd", "netbsd11-i386"), "compiler-smoke"),
}


def suites_for(profile):
    if profile == "merge":
        return SUITES
    if profile == "release":
        return {**SUITES, **EXTRA_RELEASE_SUITES}
    raise ValueError("Unknown native CI profile")


def matrix_for(profile):
    suites = suites_for(profile)
    if profile == 'release':
        require_complete_release_targets(suites)
    return {"include": [{"target": target, "suite": suite}
                        for target, suite in suites.items()]}


def collect(root, sha, profile="merge"):
    suites = suites_for(profile)
    expected = {f"native-ci-os-{target}" for target in suites}
    if {entry.name for entry in root.iterdir()} != expected:
        raise ValueError("Native evidence is missing or contains an unexpected OS")
    results = {}
    for target, suite in suites.items():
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

    return results


def deploy_receipt(results, sha):
    # Keep the existing exact-SHA deployment verifier's three-OS contract.
    return {"ok": True, "suite": "core", "source_sha": sha, "targets": list(BASE_TARGETS),
            "results": [results[target] for target in BASE_TARGETS]}


def verify_release(receipt, sha):
    expected = suites_for("release")
    require_complete_release_targets(expected)
    if receipt.get("source_sha") != sha or receipt.get("profile") != "release":
        raise ValueError("Release fleet evidence must match the exact release commit")
    results = receipt.get("results")
    if not isinstance(results, dict) or set(results) != set(expected):
        raise ValueError("Release fleet evidence is incomplete")
    for target, suite in expected.items():
        row = results[target]
        if (row.get("target"), row.get("suite"), row.get("source_sha"), row.get("status")) != (
                target, suite, sha, "passed"):
            raise ValueError(f"Invalid release fleet evidence for {target}")


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    matrix = commands.add_parser("matrix")
    matrix.add_argument("profile", choices=("merge", "release"))
    aggregate = commands.add_parser("collect")
    aggregate.add_argument("root", type=Path)
    aggregate.add_argument("sha")
    aggregate.add_argument("profile", choices=("merge", "release"))
    smoke = commands.add_parser("record-compiler-smoke")
    smoke.add_argument("root", type=Path)
    smoke.add_argument("sha")
    smoke.add_argument("target", choices=[target for target, suite in EXTRA_RELEASE_SUITES.items()
                                         if suite == "compiler-smoke"])
    verify = commands.add_parser("verify-release")
    verify.add_argument("receipt", type=Path)
    verify.add_argument("sha")
    args = parser.parse_args()
    if args.command == "matrix":
        print("matrix=" + json.dumps(matrix_for(args.profile), separators=(",", ":")))
    elif args.command == "collect":
        results = collect(args.root, args.sha, args.profile)
        write_json(args.root / "results.json", deploy_receipt(results, args.sha))
        if args.profile == "release":
            write_json(args.root / "release-fleet.json",
                       {"profile": "release", "source_sha": args.sha, "results": results})
    elif args.command == "record-compiler-smoke":
        row = {"target": args.target, "suite": "compiler-smoke", "source_sha": args.sha, "status": "passed"}
        write_json(args.root / "results.json", {"ok": True, "suite": row["suite"], "source_sha": args.sha,
                                               "targets": [args.target], "results": [row]})
    else:
        verify_release(json.loads(args.receipt.read_text(encoding="utf8")), args.sha)


if __name__ == "__main__":
    main()
