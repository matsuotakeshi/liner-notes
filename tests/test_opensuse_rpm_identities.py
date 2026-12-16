"""Synthetic header fixtures supplement real i586 RPM transaction checks."""

from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ci"))
import opensuse_rpm_identities as ids


class IdentityTests(unittest.TestCase):
    def setUp(self):
        self.files = list(dict.fromkeys(ids.OWNERS.values())) + ["liner-notes-apparmor"]
        self.provided = {
            pkg: [cap for cap, owner in ids.OWNERS.items() if owner == pkg] for pkg in self.files
        }
        self.required = {pkg: [] for pkg in self.files}
        self.required["liner-notes-link"] = ["group(liner_notes_linkctl)"]

    def query(self, path, query):
        if query == "%{NAME}":
            return path
        if query == "[%{PROVIDENAME}\\n]":
            return "\n".join(self.provided[path])
        self.assertEqual(query, "[%{REQUIRENAME}\\n]")
        return "\n".join(self.required[path])

    def verify(self):
        with patch.object(ids, "header", side_effect=self.query):
            ids.verify(self.files)

    def test_providers_are_complete_and_unique(self):
        self.verify()
        self.provided["liner-notes-web"].append("group(liner_notes)")
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            self.verify()

    def test_absent_implicit_group_is_not_advertised(self):
        self.provided["liner-notes-link"].append("group(liner_notes_link)")
        with self.assertRaisesRegex(ValueError, "Unexpected"):
            self.verify()

    def test_missing_requirement_is_rejected(self):
        self.required["liner-notes-link"].append("group(liner_notes_missing)")
        with self.assertRaisesRegex(ValueError, "Unsatisfied"):
            self.verify()

    def test_rpm_query_failure_is_not_an_empty_list(self):
        error = subprocess.CalledProcessError(1, ["rpm"])
        with (
            patch.object(ids.subprocess, "check_output", side_effect=error),
            self.assertRaises(type(error)),
        ):
            ids.identities(Path("test.rpm"), "REQUIRENAME")


if __name__ == "__main__":
    unittest.main()
