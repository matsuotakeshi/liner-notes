"""Check that uneven, missing or short worker runs cannot count as a pass."""

from types import SimpleNamespace
import unittest

from test_zmodem_soak import summarize


class SoakEvidence(unittest.TestCase):
    def setUp(self):
        self.args = SimpleNamespace(seconds=2, parallel=2, min_batches=2, files=16, size=1024)
        self.rows = [
            dict(
                worker=i,
                opened_ns=i,
                end_ns=2_000_000_001 + i,
                batches=i + 2,
                verified_bytes=(i + 2) * 16384,
            )
            for i in range(2)
        ]

    def test_shared_interval_and_totals(self):
        self.assertEqual(
            summarize(self.rows, self.args),
            dict(overlap_ns=2_000_000_000, batches=5, verified_files=80, verified_bytes=81920),
        )

    def test_individual_durations_do_not_prove_overlap(self):
        self.rows[1].update(opened_ns=2)
        with self.assertRaisesRegex(ValueError, "interval"):
            summarize(self.rows, self.args)

    def test_missing_or_duplicate_slot(self):
        for rows in (self.rows[:1], [self.rows[0]] * 2):
            with self.assertRaisesRegex(ValueError, "worker"):
                summarize(rows, self.args)

    def test_each_worker_must_repeat_and_account_for_every_byte(self):
        for patch in (dict(batches=1, verified_bytes=16384), dict(verified_bytes=32767)):
            with self.assertRaisesRegex(ValueError, "counts"):
                summarize([dict(self.rows[0], **patch), self.rows[1]], self.args)


if __name__ == "__main__":
    unittest.main()
