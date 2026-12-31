"""Validate independent native CI results and collect the deployment receipt."""

import argparse
import json
import os
from pathlib import Path

from incremental_scope import TARGETS

BASE_TARGETS = ("freebsd", "rocky", "debian13")
SUITES = {
    **dict.fromkeys((*BASE_TARGETS, "solaris"), "core"),
    **dict.fromkeys(("freebsd14-i386", "debian12-i386", "opensuse-i586"), "x86-core"),
}


EXTRA_RELEASE_SUITES = {
    **dict.fromkeys(("debian12", "ubuntu"), "core"),
    **dict.fromkeys(
        (
            "freebsd14",
            "netbsd",
            "netbsd11-i386",
            "ubuntu22",
            "ubuntu24",
            "ubuntu26",
            "openbsd8",
            "openbsd8-i386",
        ),
        "compiler-smoke",
    ),
}


def suites_for(profile):
    if profile == "merge":
        return SUITES
    if profile == "release":
        return {**SUITES, **EXTRA_RELEASE_SUITES}
    raise ValueError("Unknown native CI profile")


def selected_suites(profile, domain):
    suites = suites_for(profile)
    if domain == "full":
        return suites
    if profile != "merge" or domain not in TARGETS:
        raise ValueError("Only merge CI can use an isolated platform scope")
    return {target: suites[target] for target in TARGETS[domain]}


def matrix_for(profile, domain="full"):
    return {
        "include": [
            {"target": target, "suite": suite}
            for target, suite in selected_suites(profile, domain).items()
        ]
    }


def _matches_worker(row, target, suite, sha):
    """Require the same explicit suite and successful run in both receipt formats."""
    identity = row.get("target"), row.get("suite"), row.get("source_sha"), row.get("status")
    return identity == (target, suite, sha, "passed")


def collect(root, sha, profile="merge", domain="full"):
    suites = selected_suites(profile, domain)
    expected = {f"native-ci-os-{target}" for target in suites}
    if {entry.name for entry in root.iterdir()} != expected:
        raise ValueError("Native evidence is missing or contains an unexpected OS")
    results = {}
    for target, suite in suites.items():
        receipt = json.loads((root / f"native-ci-os-{target}" / "results.json").read_text())
        rows = receipt.get("results")
        if (
            receipt.get("ok") is not True
            or receipt.get("suite") != suite
            or receipt.get("source_sha") != sha
            or receipt.get("targets") != [target]
            or not isinstance(rows, list)
            or len(rows) != 1
        ):
            raise ValueError(f"Invalid native evidence for {target}")
        row = rows[0]
        if not _matches_worker(row, target, suite, sha):
            raise ValueError(f"Mismatched native evidence for {target}")
        results[target] = row

    return results


def coverage_summary(results):
    # Do not change the release or deployment receipt schema. These are the
    # bounds of the selected suites, not a statement about other workflows.
    lines = ["OS | Executed suite | Scope of this receipt", "--- | --- | ---"]
    for target, row in results.items():
        suite = row["suite"]
        coverage = {
            "compiler-smoke": "compiler/ABI only; no runtime or package acceptance",
            "core": "core; package lifecycle requires separate evidence",
            "x86-core": "32-bit core; package lifecycle requires separate evidence",
        }[suite]
        lines.append(f"{target} | {suite} | {coverage}")
    return "\n".join(lines)


def deploy_receipt(results, sha):
    # Keep the existing exact-SHA deployment verifier's three-OS contract.
    return {
        "ok": True,
        "suite": "core",
        "source_sha": sha,
        "targets": list(BASE_TARGETS),
        "results": [results[target] for target in BASE_TARGETS],
    }


def release_gate(event, numbered, run_id, attempt):
    # A manual release exercise is useful but never a numbered push.
    if event not in ("push", "workflow_dispatch") or (event == "push" and numbered != "true"):
        raise ValueError("Unexpected release profile selection")
    if any(type(n) is not int or n < 1 for n in (run_id, attempt)):
        raise ValueError("Invalid native aggregation run or attempt")
    return {
        "event": event,
        "numbered_push": event == "push",
        "run_id": run_id,
        "aggregate_attempt": attempt,
        "domain": "full",
    }


def verify_release(receipt, sha, *, run_id=None, attempt=None):
    expected = suites_for("release")
    if receipt.get("source_sha") != sha or receipt.get("profile") != "release":
        raise ValueError("Release fleet evidence must match the exact release commit")
    if run_id is not None or attempt is not None or "gate" in receipt:
        gate = receipt.get("gate")
        if not isinstance(gate, dict):
            raise ValueError("Missing native release gate")
        expected_gate = release_gate(
            gate.get("event"), "true", gate.get("run_id"), gate.get("aggregate_attempt")
        )
        if (
            type(gate.get("numbered_push")) is not bool
            or gate != expected_gate
            or (run_id is not None and run_id != gate["run_id"])
            or (attempt is not None and attempt != gate["aggregate_attempt"])
        ):
            raise ValueError("Native release gate does not match the selected run")
    results = receipt.get("results")
    if not isinstance(results, dict) or set(results) != set(expected):
        raise ValueError("Release fleet evidence is incomplete")
    for target, suite in expected.items():
        row = results[target]
        if not _matches_worker(row, target, suite, sha):
            raise ValueError(f"Invalid release fleet evidence for {target}")


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf8")


def _parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    matrix = commands.add_parser("matrix")
    matrix.add_argument("profile", choices=("merge", "release"))
    matrix.add_argument("--domain", default="full")
    aggregate = commands.add_parser("collect")
    aggregate.add_argument("root", type=Path)
    aggregate.add_argument("sha")
    aggregate.add_argument("profile", choices=("merge", "release"))
    aggregate.add_argument("--domain", default="full")
    smoke = commands.add_parser("record-compiler-smoke")
    smoke.add_argument("root", type=Path)
    smoke.add_argument("sha")
    smoke.add_argument(
        "target",
        choices=[
            target for target, suite in EXTRA_RELEASE_SUITES.items() if suite == "compiler-smoke"
        ],
    )
    verify = commands.add_parser("verify-release")
    verify.add_argument("receipt", type=Path)
    verify.add_argument("sha")
    verify.add_argument("--run-id", type=int, required=True)
    verify.add_argument("--attempt", type=int, required=True)
    return parser.parse_args()


def _write_release_fleet(args, results):
    gate = release_gate(
        os.environ["GITHUB_EVENT_NAME"],
        os.getenv("NUMBERED_RELEASE"),
        int(os.environ["GITHUB_RUN_ID"]),
        int(os.environ["GITHUB_RUN_ATTEMPT"]),
    )
    fleet = {"profile": "release", "source_sha": args.sha, "results": results, "gate": gate}
    verify_release(fleet, args.sha, run_id=gate["run_id"], attempt=gate["aggregate_attempt"])
    write_json(args.root / "release-fleet.json", fleet)
    if os.getenv("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as out:
            print(
                f"Release profile ({gate['event']}, {len(results)} targets) at `{args.sha}`\n",
                file=out,
            )
            print(coverage_summary(results), file=out)


def _collect_receipts(args):
    results = collect(args.root, args.sha, args.profile, args.domain)
    print(coverage_summary(results))
    if args.domain == "full":
        write_json(args.root / "results.json", deploy_receipt(results, args.sha))
    else:
        write_json(
            args.root / "incremental-results.json",
            {
                "source_sha": args.sha,
                "profile": args.profile,
                "domain": args.domain,
                "results": results,
                "outside_scope": sorted(set(SUITES) - set(results)),
            },
        )
    if args.profile == "release":
        _write_release_fleet(args, results)


def _record_compiler_smoke(args):
    row = {
        "target": args.target,
        "suite": "compiler-smoke",
        "source_sha": args.sha,
        "status": "passed",
    }
    write_json(
        args.root / "results.json",
        {
            "ok": True,
            "suite": row["suite"],
            "source_sha": args.sha,
            "targets": [args.target],
            "results": [row],
        },
    )


def main():
    args = _parse_args()
    if args.command == "matrix":
        print("matrix=" + json.dumps(matrix_for(args.profile, args.domain), separators=(",", ":")))
    elif args.command == "collect":
        _collect_receipts(args)
    elif args.command == "record-compiler-smoke":
        _record_compiler_smoke(args)
    else:
        fleet = json.loads(args.receipt.read_text(encoding="utf8"))
        verify_release(fleet, args.sha, run_id=args.run_id, attempt=args.attempt)
        print(
            f"PASS {len(fleet['results'])} release targets, {fleet['gate']['event']} "
            f"run {args.run_id}/{args.attempt} at {args.sha}"
        )


if __name__ == "__main__":
    main()
