"""The protected Rocky helper runs only while the guest is leased."""

from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ci"))
import selinux_acceptance_runner as runner


class RockyAcceptanceTests(unittest.TestCase):
    def test_ssh_operations_run_inside_guest_scope(self):
        digest = hashlib.sha256((runner.ROOT / "ci/selinux_root.py").read_bytes()).hexdigest()
        sha = "a" * 40
        helper = "/usr/local/libexec/liner-notes-ci-selinux"

        for failure in (None, "checksum", "command"):
            with self.subTest(failure=failure), tempfile.TemporaryDirectory() as scratch:
                events = []

                @contextmanager
                def scope(target):
                    events.append(("acquire", target))
                    try:
                        yield
                    finally:
                        events.append(("release", target))

                def ssh(command, **kwargs):
                    events.append(("ssh", command[-1]))
                    self.assertIn("StrictHostKeyChecking=yes", command)
                    self.assertIn("ci-test@10.0.0.51", command)
                    if command[-1].startswith("sha256sum "):
                        result = "0" * 64 if failure == "checksum" else digest
                        return subprocess.CompletedProcess(command, 0, f"{result}  {helper}\n".encode())
                    if failure == "command":
                        raise subprocess.CalledProcessError(255, command)
                    kwargs["stdout"].write(b'{"acceptance": "success"}\n')
                    return subprocess.CompletedProcess(command, 0)

                directory = Path(scratch) / "report"
                with patch.object(runner, "vm_scope", scope), patch.object(runner.subprocess, "run", ssh):
                    if failure:
                        with self.assertRaises((ValueError, subprocess.CalledProcessError)):
                            runner.run_rocky(sha, directory)
                    else:
                        runner.run_rocky(sha, directory)
                        self.assertEqual((directory / "rocky.txt").read_text().strip(),
                                         '{"acceptance": "success"}')

                expected = [("acquire", "rocky"), ("ssh", f"sha256sum {helper}")]
                if failure != "checksum":
                    expected.append(("ssh", f"sudo -n {helper} {sha}"))
                self.assertEqual(events, [*expected, ("release", "rocky")])

    def test_rejects_pull_request_before_acquiring_rocky(self):
        sha = "a" * 40
        env = {"GITHUB_REF": "refs/heads/main", "GITHUB_EVENT_NAME": "pull_request",
               "GITHUB_REPOSITORY": "matsuotakeshi/liner-notes", "GITHUB_SHA": sha}
        with patch.dict(os.environ, env, clear=True), patch.object(runner, "run_rocky") as command,              patch.object(runner.subprocess, "check_output", return_value=sha):
            with self.assertRaisesRegex(ValueError, "exact trusted main"):
                runner.main()
            command.assert_not_called()


if __name__ == "__main__":
    unittest.main()
