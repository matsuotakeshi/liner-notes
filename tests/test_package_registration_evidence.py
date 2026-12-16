"""An incomplete or ambiguous package rehearsal must not produce a success report."""

import ast
import json
import os
import tempfile
from unittest.mock import patch
from pathlib import Path
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ci"))
from previous_linux_packages import registration_evidence
import previous_freebsd_package as freebsd


class RegistrationEvidence(unittest.TestCase):
    def setUp(self):
        modes = ("journal", "sqlite", "structured")
        self.rows = [
            {"stage": stage, "checks": {mode: list(checks) for mode in modes}}
            for stage, checks in (
                ("seed", ["pending", "login_denied"]),
                (
                    "upgrade",
                    [
                        "pending",
                        "login_denied",
                        "approved",
                        "mmm",
                        "next_id",
                        "restored_profile",
                        "review_denied",
                        "mash",
                    ],
                ),
                (
                    "rollback",
                    [
                        "pending",
                        "login_denied",
                        "original_unchanged",
                        "rollback_next_id",
                        "rollback_relogin",
                        "candidate_unchanged",
                    ],
                ),
            )
        ]

    def parse(self, rows):
        return registration_evidence("\n".join(map(json.dumps, rows)).encode())

    def test_complete_in_order(self):
        self.assertEqual(self.parse(self.rows), {r["stage"]: r["checks"] for r in self.rows})

    def test_missing_duplicate_or_reordered_stage(self):
        a, b, c = self.rows
        for records in ([a, b], [a, b, b], [b, a, c], [a, b, c, c]):
            with self.assertRaises(ValueError):
                self.parse(records)

    def test_missing_rollback_proof(self):
        for mode in self.rows[2]["checks"]:
            for required in ("rollback_next_id", "rollback_relogin", "candidate_unchanged"):
                records = json.loads(json.dumps(self.rows))
                records[2]["checks"][mode].remove(required)
                with self.subTest(mode=mode, required=required), self.assertRaises(ValueError):
                    self.parse(records)

    def test_missing_storage(self):
        del self.rows[1]["checks"]["structured"]
        with self.assertRaises(ValueError):
            self.parse(self.rows)

    def test_missing_denial(self):
        self.rows[2]["checks"]["sqlite"].remove("login_denied")
        with self.assertRaises(ValueError):
            self.parse(self.rows)

    def test_freebsd_rehearsal_refuses_root(self):
        with (
            mock.patch.object(freebsd.os, "geteuid", return_value=0, create=True),
            mock.patch.object(sys, "platform", "freebsd15"),
            mock.patch.object(freebsd.platform, "release", return_value="15.1-RELEASE"),
            mock.patch.object(freebsd.platform, "machine", return_value="amd64"),
            self.assertRaisesRegex(ValueError, "unprivileged"),
        ):
            freebsd.rehearse(None)

    def test_freebsd_template_pin_and_identity(self):
        tree = ast.parse(
            (Path(freebsd.__file__).with_name("prepare_freebsd_upgrade_template.py")).read_bytes()
        )
        (pins,) = [
            ast.literal_eval(node.value)
            for node in tree.body
            if isinstance(node, ast.Assign)
            and getattr(node.targets[0], "id", None) == "OFFICIAL_BASELINES"
        ]
        self.assertEqual(pins["0.77"], (freebsd.SOURCE, freebsd.PACKAGE_HASH))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / freebsd.PACKAGE
            path.write_bytes(b"unrelated")
            for key in ("old_version", "old_release_source_sha", "old_package_sha256", None):
                profile = dict(
                    old_version="0.77",
                    old_release_source_sha=freebsd.SOURCE,
                    old_package_sha256=freebsd.PACKAGE_HASH,
                )
                if key:
                    profile[key] = "wrong"
                with (
                    self.subTest(key=key),
                    self.assertRaisesRegex(ValueError, "baseline" if key else "pkg"),
                ):
                    freebsd.verify_package(path, profile)

    @patch.dict(os.environ, GITHUB_SHA="c" * 40, GITHUB_RUN_ID="7", GITHUB_RUN_ATTEMPT="2")
    def test_freebsd_payload_receipt_is_not_installation(self):
        old = {k: freebsd.PAYLOAD[k] for k in ("runtime", "dbconvert")}
        guest = dict(
            station_display=True,
            release="15.1-RELEASE-p1",
            binaries=dict(old=old, new=dict(old, runtime="e" * 64)),
            receipts=list(map(json.dumps, self.rows)),
        )
        report = freebsd.finalize(guest)
        self.assertFalse(report["package_install"])
        self.assertEqual(report["registration"], self.parse(self.rows))
        self.assertEqual(report["source_sha"], "c" * 40)
        self.assertEqual(report["attempt"], "2")
        for update in (
            dict(release="14.4-RELEASE"),
            dict(station="private"),
            dict(station_display=False),
            dict(binaries=dict(old=old, new=old)),
            dict(receipts=guest["receipts"][:2]),
            dict(binaries=dict(guest["binaries"], old=dict(old, dbconvert="d" * 64))),
        ):
            with self.assertRaises(ValueError):
                freebsd.finalize(dict(guest, **update))

    def test_unexpected_station_fields(self):
        self.rows[0]["station"] = "unexpected"
        with self.assertRaises(ValueError):
            self.parse(self.rows)


if __name__ == "__main__":
    unittest.main()
