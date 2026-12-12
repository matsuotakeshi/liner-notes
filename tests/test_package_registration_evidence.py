"""An incomplete or ambiguous package rehearsal must not produce a success report."""
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ci"))
from previous_linux_packages import registration_evidence


class RegistrationEvidence(unittest.TestCase):
    def setUp(self):
        modes = ("journal", "sqlite", "structured")
        self.rows = [
            {"stage": stage, "checks": {mode: list(checks) for mode in modes}}
            for stage, checks in (
                ("seed", ["pending", "login_denied"]),
                ("upgrade", ["pending", "login_denied", "approved", "mmm", "next_id",
                             "restored_profile", "review_denied", "mash"]),
                ("rollback", ["pending", "login_denied", "original_unchanged"]),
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

    def test_missing_storage(self):
        del self.rows[1]["checks"]["structured"]
        with self.assertRaises(ValueError):
            self.parse(self.rows)

    def test_missing_denial(self):
        self.rows[2]["checks"]["sqlite"].remove("login_denied")
        with self.assertRaises(ValueError):
            self.parse(self.rows)

    def test_unexpected_station_fields(self):
        self.rows[0]["station"] = "unexpected"
        with self.assertRaises(ValueError):
            self.parse(self.rows)


if __name__ == "__main__":
    unittest.main()
