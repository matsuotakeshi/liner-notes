"""The protected Rocky helper runs only while the guest is leased."""

import base64
from contextlib import contextmanager
import hashlib
import io
import json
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
    sha = "a" * 40
    payload = b"candidate bytes transported from the Enforcing guest"

    def response(self, **fields):
        receipt = dict(
            source_sha=self.sha,
            enforcing=True,
            acceptance="success",
            policy_version="0.3.1-2.el10",
            rpm_filename="liner-notes-selinux-0.3.1-2.el10.noarch.rpm",
            rpm_sha256=hashlib.sha256(self.payload).hexdigest(),
            rpm_size=len(self.payload),
        )
        receipt.update(fields)
        return (
            b"native diagnostics\n"
            + runner.RPM_MARKER
            + base64.b64encode(self.payload)
            + b"\n"
            + json.dumps(receipt).encode()
            + b"\n"
        )

    def helper_checksums(self):
        return "".join(
            hashlib.sha256((runner.ROOT / source).read_bytes()).hexdigest() + "  " + path + "\n"
            for path, source in runner.HELPERS.items()
        )

    def test_ssh_operations_run_inside_guest_scope(self):
        checksums = self.helper_checksums()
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
                        output = "bad" if failure == "checksum" else checksums
                        return subprocess.CompletedProcess(command, 0, output.encode())
                    kwargs["stdout"].write(self.response())
                    return subprocess.CompletedProcess(command, 1 if failure == "command" else 0)

                directory = Path(scratch) / "report"
                with (
                    patch.object(runner, "vm_scope", scope),
                    patch.object(runner.subprocess, "run", ssh),
                ):
                    if failure:
                        with self.assertRaises((ValueError, subprocess.CalledProcessError)):
                            runner.run_rocky(self.sha, directory)
                        self.assertFalse((directory / "candidate").exists())
                    else:
                        runner.run_rocky(self.sha, directory)
                        files = list((directory / "candidate").glob("*.rpm"))
                        self.assertEqual([f.read_bytes() for f in files], [self.payload])
                        receipt = json.loads(
                            (directory / "candidate/SELINUX-ACCEPTANCE.json").read_bytes()
                        )
                        self.assertEqual(receipt["rpm_filename"], files[0].name)
                    self.assertNotIn(runner.RPM_MARKER, (directory / "rocky.txt").read_bytes())

                expected = [("acquire", "rocky"), ("ssh", "sha256sum " + " ".join(runner.HELPERS))]
                if failure != "checksum":
                    expected.append(
                        ("ssh", f"sudo -n /usr/local/libexec/liner-notes-ci-selinux {self.sha}")
                    )
                self.assertEqual(events, [*expected, ("release", "rocky")])

    def test_interrupted_ssh_releases_guest_without_publishing_partial_output(self):
        for step in ("checksum", "acceptance"):
            with (
                self.subTest(step=step),
                tempfile.TemporaryDirectory() as scratch,
                patch.object(runner, "vm_scope") as lease,
                patch.object(runner.subprocess, "run") as invoke,
            ):
                directory = Path(scratch) / "report"
                handles = []

                def interrupt(command, **options):
                    self.assertIs(options["stdin"], subprocess.DEVNULL)
                    if command[-1].startswith("sha256sum "):
                        self.assertTrue(options["check"])
                        self.assertEqual(options["timeout"], 60)
                        self.assertEqual(options["stdout"], subprocess.PIPE)
                        handles.append(options["stderr"])
                        handles[-1].write(b"checksum diagnostic\n")
                        if step == "acceptance":
                            return subprocess.CompletedProcess(
                                command, 0, self.helper_checksums().encode()
                            )
                    else:
                        self.assertTrue(handles[0].closed)
                        self.assertFalse(options["check"])
                        self.assertEqual(options["timeout"], 1800)
                        self.assertEqual(options["stderr"], subprocess.STDOUT)
                        handles.append(options["stdout"])
                        # A complete-looking receipt cannot substitute for a command result.
                        handles[-1].write(self.response())
                    raise subprocess.TimeoutExpired(command, options["timeout"])

                invoke.side_effect = interrupt
                with self.assertRaises(subprocess.TimeoutExpired):
                    runner.run_rocky(self.sha, directory)
                lease.assert_called_once_with("rocky")
                lease.return_value.__exit__.assert_called_once()
                self.assertEqual(invoke.call_count, 1 if step == "checksum" else 2)
                self.assertTrue(all(handle.closed for handle in handles))
                self.assertEqual((directory / "rocky.txt").read_bytes(), b"checksum diagnostic\n")
                self.assertFalse((directory / "candidate").exists())

    def test_each_installed_helper_must_match_before_start(self):
        expected = {
            "/usr/local/libexec/liner-notes-ci-selinux": "ci/selinux_rpm_root.py",
            "/usr/local/libexec/liner-notes-ci/selinux_root.py": "ci/selinux_root.py",
        }
        self.assertEqual(runner.HELPERS, expected)
        lines = [
            hashlib.sha256((runner.ROOT / source).read_bytes()).hexdigest() + "  " + path
            for path, source in expected.items()
        ]
        first, second = lines
        for reported in (
            [first],
            [second],
            [first, first],
            [second, first],
            [first, second, first],
            ["0" * 64 + first[64:], second],
            [first, "0" * 64 + second[64:]],
        ):
            response = ("\n".join(reported) + "\n").encode()
            with (
                self.subTest(reported=reported),
                tempfile.TemporaryDirectory() as scratch,
                patch.object(runner, "vm_scope") as lease,
                patch.object(runner.subprocess, "run") as invoke,
            ):
                directory = Path(scratch) / "report"
                invoke.return_value = subprocess.CompletedProcess([], 0, response)
                with self.assertRaisesRegex(ValueError, "helper differs"):
                    runner.run_rocky(self.sha, directory)
                invoke.assert_called_once()
                self.assertEqual(invoke.call_args.args[0][-1], "sha256sum " + " ".join(expected))
                lease.return_value.__exit__.assert_called_once()
                self.assertFalse((directory / "candidate").exists())

    def test_failed_command_precedes_receipt_parsing_and_retains_diagnostics(self):
        response = b"fixture failed\n" + runner.RPM_MARKER + b"AAAA\nnot json\n"
        with tempfile.TemporaryDirectory() as scratch:
            directory = Path(scratch)
            with self.assertRaises(subprocess.CalledProcessError):
                runner.save_response(
                    io.BytesIO(response), directory, self.sha, subprocess.CompletedProcess([], 1)
                )
            self.assertEqual((directory / "rocky.txt").read_bytes(), b"fixture failed\nnot json\n")
            self.assertFalse((directory / "candidate").exists())

    def test_rejects_unbound_or_ambiguous_rpm(self):
        messages = [
            self.response(rpm_sha256="0" * 64),
            self.response(source_sha="b" * 40),
            self.response(rpm_size=1),
            self.response(enforcing=False),
            self.response(enforcing=1),
            self.response(acceptance="pending"),
            self.response(
                policy_version="0.3.1-2.el9",
                rpm_filename="liner-notes-selinux-0.3.1-2.el9.noarch.rpm",
            ),
            runner.RPM_MARKER + b"A" * (2 * runner.RPM_LIMIT) + b"\n",
            self.response(rpm_filename="../outside.rpm"),
            runner.RPM_MARKER + b"AAAA\n" + self.response(),
            self.response().replace(runner.RPM_MARKER, b"LOST_"),
            self.response().replace(base64.b64encode(self.payload), b"****"),
        ]
        for message in messages:
            with self.subTest(message=message[:40]), tempfile.TemporaryDirectory() as scratch:
                directory = Path(scratch)
                with self.assertRaises(ValueError):
                    runner.save_response(
                        io.BytesIO(message), directory, self.sha, subprocess.CompletedProcess([], 0)
                    )
                self.assertFalse((directory / "candidate").exists())

    def test_rejects_pull_request_before_acquiring_rocky(self):
        env = {
            "GITHUB_REF": "refs/heads/main",
            "GITHUB_EVENT_NAME": "pull_request",
            "GITHUB_REPOSITORY": "matsuotakeshi/liner-notes",
            "GITHUB_SHA": self.sha,
        }
        with (
            patch.dict(os.environ, env, clear=True),
            patch.object(runner, "run_rocky") as command,
            patch.object(runner.subprocess, "check_output", return_value=self.sha),
        ):
            with self.assertRaisesRegex(ValueError, "exact trusted main"):
                runner.main()
            command.assert_not_called()


if __name__ == "__main__":
    unittest.main()
