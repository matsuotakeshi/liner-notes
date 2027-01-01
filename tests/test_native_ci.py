#!/usr/bin/env python3
"""PR-safe native orchestration tests. No LAN keys, SSH or production access."""

import hashlib
from contextlib import contextmanager
import io
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import unittest
from unittest.mock import Mock, patch


import yaml
from liner_test_paths import ROOT
from workflow_fixture import read_workflow

sys.path.insert(0, str(ROOT / "ci"))
from native_ci import (
    all_passed,
    parse_result,
    remote_directory_command,
    require_trusted_main,
    run_parallel,
    ssh_options,
    supervise,
    validate_remote_directory,
)
import native_ci
import native_remote
from native_receipts import release_gate
from native_receipts import (
    coverage_summary,
    BASE_TARGETS,
    SUITES,
    collect,
    deploy_receipt,
    matrix_for,
    suites_for,
    verify_release,
)
import x86_package
import test_x86_installed_link as installed_link
from native_process_fixture import finish_worker
from native_remote import RESULT, commands_for, host_lock, unpack
from solaris_package import write_manifest

SHA = "a" * 40


def _passing_rows(suites):
    """Build a fresh set of per-target results for aggregation and missing-target tests."""
    return {
        target: dict(target=target, suite=suite, source_sha=SHA, status="passed")
        for target, suite in suites.items()
    }


def _write_release_artifacts(root):
    """Stage independent worker outputs for the CLI collection test."""
    for target, suite in suites_for("release").items():
        folder = root / ("native-ci-os-" + target)
        folder.mkdir()
        row = dict(target=target, source_sha=SHA, suite=suite, status="passed")
        evidence = dict(ok=True, targets=[target], source_sha=SHA, suite=suite, results=[row])
        (folder / "results.json").write_text(json.dumps(evidence), encoding="utf8")


class PolicyTests(unittest.TestCase):
    def test_release_gate_cli_collects_all_targets_and_rejects_stale_attempt(self):
        tool = [sys.executable, str(ROOT / "ci/native_receipts.py")]
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _write_release_artifacts(root)
            env = dict(
                os.environ,
                GITHUB_EVENT_NAME="push",
                NUMBERED_RELEASE="true",
                GITHUB_RUN_ID="301",
                GITHUB_RUN_ATTEMPT="2",
                GITHUB_STEP_SUMMARY=str(root / "summary"),
            )
            subprocess.run(
                [*tool, "collect", root, SHA, "release"], env=env, check=True, capture_output=True
            )
            receipt = root / "release-fleet.json"
            self.assertIn("17 targets", (root / "summary").read_text(encoding="utf8"))
            self.assertTrue(json.loads(receipt.read_text(encoding="utf8"))["gate"]["numbered_push"])
            verify = [*tool, "verify-release", receipt, SHA, "--run-id", "301", "--attempt"]
            subprocess.run([*verify, "2"], check=True, capture_output=True)
            rejected = subprocess.run([*verify, "1"], capture_output=True)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertIn(b"does not match the selected run", rejected.stderr)

    def test_collection_and_release_reject_mismatched_worker_rows(self):
        suites = suites_for("release")
        rows = _passing_rows(suites)
        receipt = dict(profile="release", source_sha=SHA, results=rows)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _write_release_artifacts(root)
            self.assertEqual(collect(root, SHA, "release"), rows)
            verify_release(receipt, SHA)
            for target in ("solaris", "debian12-i386", "openbsd8-i386"):
                path = root / f"native-ci-os-{target}" / "results.json"
                original = path.read_bytes()
                evidence = json.loads(original)
                changes = {
                    "target": "rocky",
                    "source_sha": "b" * 40,
                    "suite": "core" if suites[target] != "core" else "compiler-smoke",
                    "status": "cancelled",
                }
                for key, value in changes.items():
                    with self.subTest(target=target, field=key):
                        altered = {**rows[target], key: value}
                        changed = dict(evidence, results=[altered])
                        path.write_text(json.dumps(changed), encoding="utf8")
                        with self.assertRaisesRegex(ValueError, "Mismatched native evidence"):
                            collect(root, SHA, "release")
                        fleet = dict(receipt, results={**rows, target: altered})
                        with self.assertRaisesRegex(ValueError, "Invalid release fleet evidence"):
                            verify_release(fleet, SHA)
                path.write_bytes(original)

    def test_release_fleet_is_bound_to_the_selected_aggregation(self):
        rows = _passing_rows(suites_for("release"))
        self.assertEqual(len(rows), 17)
        gate = release_gate("push", "true", 301, 2)
        receipt = dict(profile="release", source_sha=SHA, results=rows, gate=gate)
        verify_release(receipt, SHA, run_id=301, attempt=2)
        manual = release_gate("workflow_dispatch", "false", 302, 1)
        self.assertIs(manual["numbered_push"], False)
        verify_release(dict(receipt, gate=manual), SHA, run_id=302, attempt=1)
        for event in ("push", "pull_request"):
            with self.assertRaises(ValueError):
                release_gate(event, "false", 301, 2)
        for bad in (
            None,
            manual,
            dict(gate, aggregate_attempt=1),
            dict(gate, run_id=302),
            dict(gate, numbered_push=False),
            dict(gate, run_id=True),
            dict(gate, domain="debian"),
        ):
            with self.subTest(gate=bad), self.assertRaises(ValueError):
                verify_release(dict(receipt, gate=bad), SHA, run_id=301, attempt=2)
        with self.assertRaises(ValueError):
            verify_release(
                {k: v for k, v in receipt.items() if k != "gate"}, SHA, run_id=301, attempt=2
            )

    def test_release_response_distinguishes_disconnect_invalid_and_rejection(self):
        native_ci.verify_release_response(b'{"released":true}\n')
        for response, message in (
            (b'', 'closed without a response'),
            (b'not-json\n', 'invalid coordinator response'),
            (b'{"released":false}\n', 'coordinator rejected release'),
        ):
            with self.subTest(response=response), self.assertRaisesRegex(RuntimeError, message):
                native_ci.verify_release_response(response)

    def test_scope_release_failure_preserves_native_evidence(self):
        @contextmanager
        def scope(target):
            self.assertEqual(target, 'freebsd')
            yield
            raise RuntimeError('coordinator closed without a response')

        for native_status in ('passed', 'failed'):
            native = {
                'target': 'freebsd',
                'status': native_status,
                'source_sha': SHA,
                'tests_started_at': '2026-12-08T00:00:00Z',
                'error': 'native detail',
            }
            with (
                self.subTest(native_status=native_status),
                patch.object(native_ci, 'vm_scope', scope),
            ):
                result = native_ci.run_scoped('freebsd', lambda target: native.copy())
            self.assertEqual(result['status'], 'failed')
            self.assertEqual(result['native_status'], native_status)
            self.assertEqual(result['lease_release'], 'failed')
            self.assertEqual(result['source_sha'], SHA)
            self.assertEqual(result['error'], 'native detail')
            self.assertIn('closed without a response', result['lease_error'])

    def test_scope_success_and_acquisition_failure(self):
        @contextmanager
        def scope(target):
            self.assertEqual(target, 'opensuse-i386')
            yield

        with patch.object(native_ci, 'vm_scope', scope):
            result = native_ci.run_scoped(
                'opensuse-i586', lambda target: {'target': target, 'status': 'passed'}
            )
        self.assertEqual(result['lease_release'], 'confirmed')
        with patch.object(native_ci, 'vm_scope', side_effect=OSError('unavailable')):
            result = native_ci.run_scoped('freebsd', lambda target: self.fail('must not execute'))
        self.assertEqual(result['status'], 'failed')
        self.assertEqual(result['error'], 'unavailable')

    def test_freebsd_candidate_dependency_inventory(self):
        python = '/usr/local/bin/python3.12'
        for userland, patch_number in (('14.5-RELEASE-p4', 4), ('14.5-RELEASE', None)):

            def system_output(*args):
                if args == ('freebsd-version', '-u'):
                    return userland
                if args[0] == '/usr/bin/openssl':
                    return 'OpenSSL base fixture'
                if args[0] == '/usr/bin/make':
                    return python
                if args[0] == python:
                    return 'OpenSSL Python fixture'
                if args in (('pkg', '--version'), ('cc', '--version')):
                    return 'fixture'
                self.fail(args)

            with (
                self.subTest(userland=userland),
                patch.object(x86_package, 'platform') as host,
                patch.object(x86_package, 'struct') as abi,
                patch.object(x86_package.shutil, 'which', return_value=None),
                patch.object(x86_package, 'output', side_effect=system_output),
                patch('builtins.print'),
            ):
                abi.calcsize.return_value = 4
                host.system.return_value = 'FreeBSD'
                host.machine.return_value = 'i386'
                host.release.return_value = '14.5-RELEASE'
                info, _ = x86_package.inventory('freebsd14-i386')
                self.assertEqual(
                    info['freebsd_base'],
                    dict(
                        userland=userland, patch_suffix=patch_number, openssl='OpenSSL base fixture'
                    ),
                )
                self.assertEqual(
                    info['link_python_tls'],
                    dict(
                        interpreter=python,
                        source='ports_configuration',
                        openssl='OpenSSL Python fixture',
                    ),
                )
                self.assertNotIn('openssl', info['libraries'])

    def test_freebsd_link_tls_uses_packaged_interpreter_and_reports_unavailable(self):
        python = '/usr/local/bin/python3.13'
        launcher = f'#!/bin/sh\nexec "{python}" -B "/data/scripts/link_service.py" "$@"\n'
        for command, interpreter, tls in (
            (launcher, python, 'OpenSSL package fixture'),
            (launcher, python, None),
            ('#!/bin/sh\nexec /unrecognized "$@"\n', None, None),
        ):

            def probe(*args):
                if args[0] == 'tar':
                    return command
                self.assertEqual(
                    args, (python, '-I', '-B', '-c', 'import ssl; print(ssl.OPENSSL_VERSION)')
                )
                if tls is None:
                    raise subprocess.CalledProcessError(1, args)
                return tls

            with (
                self.subTest(interpreter=interpreter, tls=tls),
                patch.object(x86_package, 'output', side_effect=probe) as invoke,
            ):
                evidence = x86_package.freebsd_packaged_link_tls(Path('test.pkg'))
                self.assertEqual(
                    evidence,
                    dict(interpreter=interpreter, source='packaged_link_launcher', openssl=tls),
                )
                self.assertEqual(invoke.call_count, 2 if interpreter else 1)

    def test_installed_link_peer_requires_same_source_and_digest(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            peer = root / 'x86-amd64-runtime'
            peer.write_bytes(b'synthetic peer')
            digest = hashlib.sha256(peer.read_bytes()).hexdigest()
            (root / 'x86-amd64-runtime.sha256').write_text(f'{digest}  {peer.name}\n')
            (root / 'x86-amd64-runtime.source-sha').write_text(SHA + '\n')
            self.assertEqual(installed_link.verify_peer(root, SHA), peer)
            with self.assertRaises(ValueError):
                installed_link.verify_peer(root, 'b' * 40)
            peer.write_bytes(b'changed fixture')
            with self.assertRaises(ValueError):
                installed_link.verify_peer(root, SHA)

    def test_installed_x86_link_uses_same_run_packages_and_partial_evidence(self):
        workflow = yaml.safe_load(
            (ROOT / '.github/workflows/x86-package.yml').read_text(encoding='utf8')
        )
        for name, target in [('debian', 'debian12-i386'), ('opensuse', 'opensuse-i586')]:
            job = workflow['jobs'][name + '-transactions']
            self.assertEqual(job['needs'], 'packages')
            self.assertEqual(job['runs-on'], 'ubuntu-24.04')
            steps = job['steps']
            downloads = [
                i['with'] for i in steps if i.get('uses') == 'actions/download-artifact@v4'
            ]
            self.assertEqual(
                {i['name'] for i in downloads},
                {'liner-notes-' + target + '-packages', 'liner-notes-x86-amd64-fixture'},
            )
            self.assertFalse(any('run-id' in i for i in downloads))
            uploads = [i['with'] for i in steps if i.get('uses') == 'actions/upload-artifact@v4']
            self.assertEqual(len(uploads), 1)
            self.assertTrue(uploads[0]['path'].endswith('/X86-LINK.json'))
            self.assertEqual(uploads[0]['if-no-files-found'], 'error')

    def test_x86_workflow_is_manual_and_never_changes_default_targets(self):
        workflow = yaml.safe_load(
            (ROOT / '.github/workflows/x86-package.yml').read_text(encoding='utf8')
        )
        events = workflow.get('on', workflow.get(True))
        self.assertEqual(set(events), {'workflow_dispatch'})
        inputs = events['workflow_dispatch']['inputs']
        self.assertEqual(inputs['target']['options'], ['all', *native_remote.X86_TARGETS])
        self.assertEqual(native_ci.DEFAULT_TARGETS, ('freebsd', 'rocky', 'debian13'))
        self.assertIn("github.ref == 'refs/heads/main'", workflow['jobs']['packages']['if'])
        runner = next(
            step
            for step in workflow['jobs']['packages']['steps']
            if step.get('name') == 'Run on each selected guest'
        )
        self.assertEqual(runner['env']['CI_VM_SCOPES'], '1')
        self.assertEqual(native_ci.TARGETS['opensuse-i586'][0], 'ci-test@10.0.0.68')
        for target in native_remote.X86_TARGETS:
            self.assertNotIn(target, native_ci.DEFAULT_TARGETS)
            command = [
                'native_ci.py',
                '--target',
                target,
                '--suite',
                'x86-package',
                '--output',
                '/never',
            ]
            with (
                patch.object(sys, 'argv', command),
                patch.dict(
                    os.environ, {'GITHUB_EVENT_NAME': 'push', 'CI_VM_SCOPES': '1'}, clear=True
                ),
            ):
                with self.assertRaises(SystemExit) as rejected:
                    native_ci.main()
                self.assertEqual(rejected.exception.code, 2)

    def check_merge_matrix(self):
        workflow = read_workflow('multi-os-ci.yml')
        strategy = workflow["jobs"]["native"]["strategy"]
        self.assertEqual(strategy["max-parallel"], "4")
        self.assertEqual(strategy["matrix"], "${{ fromJSON(needs.plan.outputs.matrix) }}")
        self.assertEqual(
            {entry["target"]: entry["suite"] for entry in matrix_for("merge")["include"]}, SUITES
        )

    def check_release_coverage(self):
        fleet = read_workflow('ci-vm-fleet.yml')
        registered = set(fleet["on"]["workflow_dispatch"]["inputs"]["target"]["options"]) - {"all"}
        release = suites_for("release")
        self.assertEqual(release["openbsd8-i386"], "compiler-smoke")
        self.assertNotIn("openbsd8-i386", suites_for("merge"))
        self.assertEqual((set(release) - {"opensuse-i586"}) | {"opensuse-i386"}, registered)
        rows = _passing_rows(release)
        evidence = dict(profile="release", source_sha=SHA, results=rows)
        verify_release(evidence, SHA)
        summary = coverage_summary(rows)
        self.assertIn(
            "openbsd8-i386 | compiler-smoke | compiler/ABI only; no runtime or package acceptance",
            summary,
        )
        self.assertIn("debian12-i386 | x86-core | 32-bit core", summary)
        self.assertEqual(len(summary.splitlines()), len(release) + 2)
        rows.pop("netbsd11-i386")
        with self.assertRaisesRegex(ValueError, "incomplete"):
            verify_release(evidence, SHA)

    def check_collected_receipts(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for target, suite in SUITES.items():
                folder = root / f"native-ci-os-{target}"
                folder.mkdir()
                result = dict(target=target, suite=suite, source_sha=SHA, status="passed")
                receipt = dict(
                    ok=True, suite=suite, source_sha=SHA, targets=[target], results=[result]
                )
                (folder / "results.json").write_text(json.dumps(receipt))
            self.assertEqual(deploy_receipt(collect(root, SHA), SHA)["targets"], list(BASE_TARGETS))
            with self.assertRaisesRegex(ValueError, "Invalid native evidence"):
                collect(root, "b" * 40)
            (root / "native-ci-os-solaris" / "results.json").unlink()
            (root / "native-ci-os-solaris").rmdir()
            with self.assertRaisesRegex(ValueError, "missing"):
                collect(root, SHA)

    def test_matrix_and_receipts_require_all_seven_exact_commit_suites(self):
        self.check_merge_matrix()
        self.check_release_coverage()
        self.check_collected_receipts()

    def test_gate_uses_a_dedicated_directory_outside_repository_evidence(self):
        workflow = read_workflow('multi-os-ci.yml')
        steps = workflow["jobs"]["release-gate"]["steps"]
        download = next(
            step for step in steps if step.get("uses") == "actions/download-artifact@v4"
        )
        verify = next(
            step for step in steps if "ci/native_receipts.py collect" in step.get("run", "")
        )
        uploads = [
            step["with"]["path"]
            for step in steps
            if step.get("uses") == "actions/upload-artifact@v4"
        ]
        root = "${{ runner.temp }}/native-gate-evidence"
        self.assertEqual(download["with"]["path"], root)
        self.assertIn('"$RUNNER_TEMP/native-gate-evidence"', verify["run"])
        self.assertEqual(
            uploads,
            [
                root + "/results.json",
                root + "/incremental-results.json",
                root + "/release-fleet.json",
            ],
        )

    def test_scope_releases_guest_when_suite_raises(self):
        with patch.object(native_ci, "socket") as sockets:
            conn = sockets.socket.return_value.__enter__.return_value
            stream = conn.makefile.return_value.__enter__.return_value
            stream.readline.side_effect = [b'{"ready":true}\n', b'{"released":true}\n']
            with self.assertRaisesRegex(ValueError, "suite failed"):
                with native_ci.vm_scope("rocky"):
                    raise ValueError("suite failed")
            messages = [json.loads(call.args[0]) for call in conn.sendall.call_args_list]
            self.assertEqual(messages, [{"target": "rocky", "handoff": True}, {"done": True}])

    def test_core_worker_budgets_allow_for_slower_guests(self):
        for target, suite, limit in (
            ("solaris", "core", 7200),
            ("solaris", "ssh", 3300),
            ("freebsd", "core", 4500),
            ("rocky", "core", 4500),
            ("debian", "core", 4500),
        ):
            command = ["native_remote.py", "worker", target, SHA, "--suite", suite]
            for options, expected in (
                ([], limit),
                (["--timeout", "60"], 60),
                (["--timeout", str(limit + 1)], None),
            ):
                with (
                    self.subTest(target=target, suite=suite, options=options),
                    patch.object(sys, "argv", command + options),
                    patch.object(native_remote, "worker") as worker,
                    patch("sys.stdout", new_callable=io.StringIO),
                ):
                    self.assertEqual(native_remote.main(), int(expected is None))
                    if expected is None:
                        worker.assert_not_called()
                    else:
                        worker.assert_called_once_with(
                            target, SHA, expected, 45, suite, telnet_start_timeout=None
                        )

    def test_native_sets_bounded_io_waits(self):
        child = Mock()
        child.poll.return_value = 0
        for arguments, startup_wait in (({}, "10"), ({"telnet_start_timeout": 30}, "30")):
            with (
                self.subTest(arguments=arguments),
                patch.object(native_remote.subprocess, "Popen", return_value=child) as spawn,
                patch.object(native_remote, "heartbeat"),
            ):
                native_remote.run_commands([["test-only"]], 0, **arguments)
                env = spawn.call_args.kwargs["env"]
                self.assertEqual(env["LINER_TEST_START_TIMEOUT"], "180")
                self.assertEqual(env["LINER_TEST_AUTH_TIMEOUT"], "30")
                self.assertEqual(env["LINER_TEST_STOP_TIMEOUT"], "30")
                self.assertEqual(env["LINER_TEST_TELNET_START_TIMEOUT"], startup_wait)

    def test_only_debian_core_defaults_to_thirty_seconds_for_telnet_startup(self):
        for target, suite, override, expected in (
            ("debian", "core", None, 30),
            ("debian", "core", 15, 15),
            ("debian", "ssh", None, 10),
            ("freebsd", "core", None, 10),
            ("rocky", "core", None, 10),
            ("solaris", "core", None, 10),
        ):
            with self.subTest(target=target, suite=suite, override=override):
                self.assertEqual(
                    native_remote.effective_telnet_start_timeout(target, suite, override), expected
                )
        workflow = read_workflow('debian-build-test.yml')
        self.assertEqual(
            workflow["on"]["workflow_dispatch"]["inputs"]["telnet_start_timeout_seconds"][
                "default"
            ],
            "30",
        )

    def test_remote_only_accepts_bounded_debian_core_telnet_overrides(self):
        for target, suite, seconds, allowed in (
            ("debian", "core", 30, True),
            ("debian", "core", 120, True),
            ("debian", "core", 9, False),
            ("debian", "core", 121, False),
            ("debian", "ssh", 30, False),
            ("freebsd", "core", 30, False),
        ):
            args = [
                "native_remote.py",
                "worker",
                target,
                SHA,
                "--suite",
                suite,
                "--telnet-start-timeout",
                str(seconds),
            ]
            with (
                self.subTest(args=args),
                patch.object(sys, "argv", args),
                patch.object(native_remote, "worker") as worker,
                patch("sys.stdout", new_callable=io.StringIO),
            ):
                self.assertEqual(native_remote.main(), 0 if allowed else 1)
                if allowed:
                    worker.assert_called_once_with(
                        target, SHA, 4500, 45, suite, telnet_start_timeout=seconds
                    )
                else:
                    worker.assert_not_called()

    def test_coordinator_rejects_telnet_override_on_automatic_ci(self):
        args = [
            "native_ci.py",
            "--target",
            "debian",
            "--output",
            "unused",
            "--telnet-start-timeout",
            "30",
        ]
        with (
            patch.object(sys, "argv", args),
            patch.dict(os.environ, {"GITHUB_EVENT_NAME": "push"}),
            patch("sys.stderr", new_callable=io.StringIO) as stderr,
            self.assertRaises(SystemExit),
        ):
            native_ci.main()
        self.assertIn("requires a manual workflow", stderr.getvalue())

    def test_only_exact_trusted_main_can_reach_ssh(self):
        env = dict(
            GITHUB_REF="refs/heads/main",
            GITHUB_EVENT_NAME="push",
            GITHUB_REPOSITORY="matsuotakeshi/liner-notes",
            GITHUB_SHA=SHA,
        )
        require_trusted_main(env, SHA, SHA)
        require_trusted_main(dict(env, GITHUB_EVENT_NAME="workflow_dispatch"), SHA, SHA)
        for key, bad in (
            ("GITHUB_REF", "refs/pull/1/merge"),
            ("GITHUB_EVENT_NAME", "pull_request"),
            ("GITHUB_EVENT_NAME", "pull_request_target"),
            ("GITHUB_EVENT_NAME", "schedule"),
            ("GITHUB_REPOSITORY", "someone/fork"),
            ("GITHUB_SHA", "b" * 40),
        ):
            with self.subTest(key=key, bad=bad), self.assertRaises(ValueError):
                require_trusted_main(dict(env, **{key: bad}), SHA, SHA)
        with self.assertRaises(ValueError):
            require_trusted_main(env, SHA, "b" * 40)

    def test_solaris_directory_creation_is_private_unique_and_valid(self):
        command = remote_directory_command("solaris", "/usr/bin/python3.11")
        self.assertTrue(command.startswith("umask 077; "))
        args = shlex.split(command.removeprefix("umask 077; "))
        self.assertEqual(args[:2], ["/usr/bin/python3.11", "-c"])
        with tempfile.TemporaryDirectory() as folder:
            home = Path(folder).resolve()
            env = dict(os.environ, HOME=str(home), USERPROFILE=str(home))
            paths = []
            for _ in range(2):
                result = subprocess.run(
                    [sys.executable, *args[1:]], env=env, capture_output=True, text=True, check=True
                )
                path = Path(result.stdout.strip())
                self.assertTrue(path.is_dir())
                self.assertEqual(path.parent, home / "ci")
                remote = "/export/home/ci-test/ci/" + path.name
                self.assertEqual(validate_remote_directory("solaris", remote), remote)
                if os.name == "posix":
                    self.assertEqual(path.stat().st_mode & 0o777, 0o700)
                paths.append(path)
            self.assertNotEqual(*paths)
            self.assertTrue(all(path.is_dir() for path in paths))

    def test_directory_command_preserves_other_os_and_rejects_injection(self):
        for target in ("freebsd", "rocky", "debian"):
            self.assertEqual(
                remote_directory_command(target, "python3"),
                'umask 077; mkdir -p "$HOME/ci" && mktemp -d "$HOME/ci/native-'
                + target
                + '-XXXXXXXX"',
            )
        for python in ("python3", "/tmp/python3", "/usr/bin/python3;id", "/usr/bin/python3\n"):
            with self.subTest(python=python), self.assertRaises(ValueError):
                remote_directory_command("solaris", python)
        with self.assertRaises(ValueError):
            remote_directory_command("solaris;id", "/usr/bin/python3")

    def test_worker_inputs_follow_target_and_suite(self):
        cases = (
            ("freebsd", "core", False, False),
            ("freebsd", "ssh", True, False),
            ("solaris", "ssh", True, False),
            ("rocky", "ssh", False, False),
            ("solaris", "package", False, False),
            ("opensuse-i586", "x86-package", False, True),
            ("freebsd14-i386", "x86-core", False, False),
        )
        log, cancelled = io.BytesIO(), threading.Event()
        for target, suite, wheels, backup in cases:
            directory = "/tmp/ci/native-" + target + "-abc"
            with (
                self.subTest(target=target, suite=suite),
                patch.dict(native_ci.TARGETS, {target: ("guest", "key")}),
                patch.object(native_ci, "run_setup") as setup,
                patch.object(native_ci, "copy_offline_ssh_wheels") as copy,
            ):
                native_ci._upload_inputs(target, suite, Path("source"), directory, log, cancelled)
                transfers = [["source", "guest:" + directory + "/source.tar.gz"]]
                if backup:
                    transfers.append(
                        [
                            str(ROOT / "build/x86-amd64-backup.tar.gz"),
                            "guest:" + directory + "/x86-amd64-backup.tar.gz",
                        ]
                    )
                self.assertEqual(
                    [call.args for call in setup.call_args_list],
                    [(["scp", *ssh_options("key"), *pair], log, cancelled) for pair in transfers],
                )
                if wheels:
                    copy.assert_called_once_with("guest", "key", directory, log, cancelled)
                else:
                    copy.assert_not_called()

    def test_native_directory_accepts_solaris_underscore_only(self):
        good = "/export/home/ci-test/ci/native-solaris-XX1U_6Wa"
        self.assertEqual(validate_remote_directory("solaris", good), good)
        for target in ("freebsd", "rocky", "debian"):
            path = "/home/ci/ci/native-" + target + "-AbC01234"
            self.assertEqual(validate_remote_directory(target, path), path)
            with self.assertRaises(ValueError):
                validate_remote_directory(target, path + "_")
        for path in (
            good + "/child",
            good + ";id",
            good + "\nextra",
            good + "\n",
            good.replace("ci-test", ".."),
            good.replace("native-solaris", "native-rocky"),
            good + "$(id)",
            good + " `id`",
            "relative/" + good,
            "/export/home/ci-test/ci/native-solaris-",
            good + ".",
            "/export/home/ci-test/ci/native-solaris-XXm6u.Fb",
        ):
            with self.subTest(path=path), self.assertRaises(ValueError):
                validate_remote_directory("solaris", path)
        with self.assertRaises(ValueError):
            validate_remote_directory("../solaris", good)

    def test_host_keys_and_dedicated_keys_are_mandatory(self):
        options = ssh_options("/known/key")
        for value in (
            "/known/key",
            "IdentitiesOnly=yes",
            "BatchMode=yes",
            "PasswordAuthentication=no",
            "StrictHostKeyChecking=yes",
        ):
            self.assertIn(value, options)

    def test_solaris_package_scope(self):
        self.assertEqual(
            commands_for("solaris", "package"), [[sys.executable, "ci/solaris_package.py"]]
        )
        with self.assertRaises(ValueError):
            commands_for("freebsd", "package")
        workflow = yaml.safe_load((ROOT / ".github/workflows/solaris-package.yml").read_text())
        self.assertEqual(set(workflow[True]), {"workflow_dispatch"})
        self.assertIn("refs/heads/main", workflow["jobs"]["package"]["if"])
        self.assertEqual(workflow["concurrency"]["group"], "liner-notes-native-solaris")

    def test_solaris_receipt_must_match_source_and_archive(self):
        with tempfile.TemporaryDirectory() as folder:
            output = Path(folder)
            payload = b"fixture archive"
            archive = output / native_ci.SOLARIS_ARCHIVE
            receipt = output / native_ci.SOLARIS_RECEIPT
            archive.write_bytes(payload)
            valid = {
                "source_sha": SHA,
                "acceptance": "passed",
                "archive": archive.name,
                "sha256": hashlib.sha256(payload).hexdigest(),
            }
            receipt.write_text(json.dumps(valid), encoding="ascii")
            native_ci._verify_solaris_package(output, SHA)
            for field, value in (
                ("source_sha", "b" * 40),
                ("acceptance", "failed"),
                ("archive", "other.p5p"),
                ("sha256", "0" * 64),
            ):
                with self.subTest(field=field):
                    receipt.write_text(json.dumps({**valid, field: value}), encoding="ascii")
                    with self.assertRaisesRegex(ValueError, "Invalid Solaris package"):
                        native_ci._verify_solaris_package(output, SHA)
            receipt.write_text(json.dumps(valid), encoding="ascii")
            archive.write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "Invalid Solaris package"):
                native_ci._verify_solaris_package(output, SHA)

    @unittest.skipUnless(os.name == "posix", "IPS file modes require POSIX permissions")
    def test_solaris_package_manifest(self):
        with tempfile.TemporaryDirectory() as folder:
            stage = Path(folder) / "proto"
            settings = stage / "opt/liner-notes/share/liner-notes/config"
            settings.mkdir(parents=True)
            path = settings / "solaris.json.sample"
            path.write_text("{}")
            path.chmod(0o644)
            output = Path(folder) / "manifest"
            write_manifest(stage, output, "0.75", SHA)
            lines = output.read_text().splitlines()
            self.assertIn(f"set name=linernotes.source-sha value={SHA}", lines)
            self.assertIn("set name=variant.arch value=i386", lines)
            sample = "opt/liner-notes/share/liner-notes/config/solaris.json.sample"
            self.assertIn(f"file {sample} path={sample} owner=root group=bin mode=0644", lines)
            self.assertFalse(
                any(line.startswith(("dir path=etc ", "dir path=opt ")) for line in lines)
            )
            (settings / "invalid filename").touch()
            with self.assertRaisesRegex(ValueError, "Unsafe IPS payload path"):
                write_manifest(stage, output, "0.75", SHA)

    def test_native_test_commands_are_preserved(self):
        self.assertEqual(commands_for("freebsd"), [["make", "-j2"], ["make", "check"]])
        for target in ("rocky", "debian"):
            flags = ["CC=clang", "PYTHON=python3", "SQLITE_CFLAGS=", "SQLITE_LIBS=-lsqlite3"]
            self.assertEqual(
                commands_for(target), [["make", "-j2", *flags], ["make", *flags, "check"]]
            )

    def test_parallel_tasks_overlap_and_failure_does_not_skip_other_hosts(self):
        barrier = threading.Barrier(3)
        intervals = {}
        mutex = threading.Lock()

        def task(target):
            start = time.monotonic()
            barrier.wait(timeout=5)  # Serial scheduling would fail this test.
            time.sleep(0.05)
            with mutex:
                intervals[target] = (start, time.monotonic())
            if target == "rocky":
                raise RuntimeError("Simulated one-host failure")
            return dict(target=target, status="passed", source_sha=SHA)

        targets = ["freebsd", "rocky", "debian"]
        results = run_parallel(targets, task)
        self.assertEqual(set(intervals), set(targets))
        self.assertLess(
            max(x[0] for x in intervals.values()), min(x[1] for x in intervals.values())
        )
        self.assertEqual(
            {row["target"]: row["status"] for row in results},
            {"freebsd": "passed", "rocky": "failed", "debian": "passed"},
        )
        self.assertFalse(all_passed(results, targets, SHA))

    def test_gate_rejects_missing_duplicate_failed_cancelled_and_wrong_sha(self):
        targets = ["freebsd", "rocky", "debian"]
        good = [dict(target=t, source_sha=SHA, status="passed") for t in targets]
        self.assertTrue(all_passed(good, targets, SHA))
        for bad in (good[:-1], good + [good[0]], [good[0], good[0], good[2]]):
            self.assertFalse(all_passed(bad, targets, SHA))
        for overrides in (
            {"status": "failed"},
            {"status": "cancelled"},
            {"status": "skipped"},
            {"source_sha": "b" * 40},
        ):
            self.assertFalse(all_passed([dict(good[0], **overrides), *good[1:]], targets, SHA))

    def test_worker_receipt_must_match_exact_os_commit_and_success(self):
        with tempfile.TemporaryDirectory() as folder:
            log = Path(folder) / "worker.log"
            record = dict(target="freebsd", source_sha=SHA, status="passed")
            line = RESULT + json.dumps(record) + "\n"
            log.write_text("test output\n" + line)
            parse_result(log, "freebsd", SHA)
            for contents in (
                "",
                line + line,
                line.replace(SHA, "b" * 40),
                line.replace("freebsd", "debian"),
                line.replace("passed", "failed"),
            ):
                log.write_text(contents)
                with self.assertRaises((ValueError, RuntimeError)):
                    parse_result(log, "freebsd", SHA)

    def test_workflows_keep_lan_on_main_and_share_exclusion(self):
        names = [
            "multi-os-ci.yml",
            "freebsd-build-test.yml",
            "rocky-build-test.yml",
            "debian-build-test.yml",
        ]
        for name in names:
            doc = read_workflow(name)
            self.assertNotIn("pull_request", doc["on"])
            self.assertEqual(
                doc["concurrency"],
                dict(group="liner-notes-native-hosts", **{"cancel-in-progress": "false"}),
            )
            job = doc["jobs"]["native" if name == names[0] else "test"]
            self.assertIn("github.ref == 'refs/heads/main'", job["if"])
            self.assertIn("github.repository == 'matsuotakeshi/liner-notes'", job["if"])
            self.assertEqual(job["runs-on"], ["self-hosted", "Linux", "X64"])
            artifact = job["steps"][-1]
            self.assertEqual(artifact["if"], "${{ always() }}")
            self.assertIn("*.log", artifact["with"]["path"])
            self.assertIn("results.json", artifact["with"]["path"])
        doc = read_workflow(names[0])
        gate = doc["jobs"]["release-gate"]
        self.assertEqual(gate["needs"], ["changes", "plan", "native"])
        self.assertEqual(gate["if"], "${{ always() }}")
        self.assertIn('test "$NATIVE_RESULT" = success', gate["steps"][0]["run"])
        lint = read_workflow("native-ci-lint.yml")
        self.assertEqual(lint["jobs"]["native-source-tests"]["runs-on"], "ubuntu-24.04")


class InstalledLinkTests(unittest.TestCase):
    """Run the installed-package controller without a container or an actual child process."""

    def prepare(self, target="debian12-i386"):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.report = root / "X86-LINK.json"
        self.runtime = root / "runtime32"
        self.runtime.write_bytes(b"elf32 fixture")
        self.peer = root / "runtime64"
        self.peer.write_bytes(b"elf64 fixture")
        self.marker = root / "docker"
        self.marker.touch()
        paths = {
            "/.dockerenv": self.marker,
            "/run/systemd/system": root / "systemd",
            "/fixture": root,
            "/candidates": root,
            "/evidence/X86-LINK.json": self.report,
        }

        def fixture_path(name):
            if name in paths:
                return paths[name]
            self.assertEqual(Path(name).parent, root)
            return Path(name)

        packages = {name: {"sha256": name} for name in ("liner-notes", "liner-notes-link")}
        if target == "debian12-i386":
            flag, distro, version, arch = "DEBIAN", "debian", "12", "i386"
        else:
            flag, distro, version, arch = "SUSE", "opensuse-tumbleweed", "20270101", "i586"
        platform = "opensuse-tumbleweed-i586" if flag == "SUSE" else target
        manifest = dict(platform=platform, version="candidate", packages=packages)
        (root / "RELEASE-MANIFEST.json").write_text(json.dumps(manifest))
        (root / "X86-CANDIDATE.json").write_text('{"os_version":"native"}')
        host = Mock(environ={"LINER_DISPOSABLE_X86_" + flag: "1"})
        host.geteuid.return_value = 0
        system = Mock()
        system.freedesktop_os_release.return_value = dict(
            ID=distro, VERSION_ID=version, PRETTY_NAME="test system"
        )
        self.account = Mock()
        self.account.getpwnam.return_value = Mock(pw_uid=123, pw_gid=456)
        self.enterContext(patch.dict(sys.modules, pwd=self.account))
        self.launch = Mock()
        self.inspect = Mock()
        self.query = Mock(side_effect=[arch, "candidate", "candidate"])
        self.enterContext(
            patch.multiple(
                installed_link,
                os=host,
                platform=system,
                Path=fixture_path,
                tempfile=Mock(
                    TemporaryDirectory=lambda **kw: tempfile.TemporaryDirectory(dir=root, **kw)
                ),
                RUNTIME=self.runtime,
                verify_candidate=self.inspect,
                output=self.query,
                verify_peer=Mock(return_value=self.peer),
                subprocess=Mock(run=self.launch),
            )
        )

    def test_missing_marker_prevents_package_inspection(self):
        self.prepare()
        self.marker.unlink()
        with self.assertRaisesRegex(ValueError, "disposable"):
            installed_link.exercise("debian12-i386", SHA)
        self.query.assert_not_called()
        self.inspect.assert_not_called()
        self.launch.assert_not_called()
        self.assertFalse(self.report.exists())

    def test_wrong_link_package_stops_before_peer_setup(self):
        self.prepare()
        self.query.side_effect = ["i386", "candidate", "old"]
        with self.assertRaisesRegex(ValueError, "liner-notes-link"):
            installed_link.exercise("debian12-i386", SHA)
        self.inspect.assert_called_once_with(self.peer.parent, "debian12-i386", SHA)
        self.account.getpwnam.assert_not_called()
        self.launch.assert_not_called()
        self.assertFalse(self.report.exists())

    def test_process_failure_removes_peer_copy_and_withholds_evidence(self):
        def fail(argv, **options):
            self.account.getpwnam.assert_called_once_with("nobody")
            identity = (options["user"], options["group"], options["extra_groups"])
            self.assertEqual(identity, (123, 456, []))
            self.assertIs(options["check"], True)
            local = Path(argv[argv.index("--amd64-peer") + 1])
            self.assertNotEqual(local, self.peer)
            self.assertEqual(local.read_bytes(), self.peer.read_bytes())
            self.assertFalse(self.report.exists())
            raise subprocess.CalledProcessError(1, argv)

        self.prepare()
        self.launch.side_effect = fail
        with self.assertRaises(subprocess.CalledProcessError) as raised:
            installed_link.exercise("debian12-i386", SHA)
        argv = raised.exception.cmd
        self.assertFalse(Path(argv[argv.index("--amd64-peer") + 1]).parent.exists())
        self.assertTrue(self.peer.is_file())
        self.assertFalse(self.report.exists())

    def test_suse_success_records_both_packages_and_removes_the_copy(self):
        self.prepare("opensuse-i586")
        installed_link.exercise("opensuse-i586", SHA)
        arch_query = ("rpm", "-q", "--qf", "%{ARCH}", "liner-notes")
        self.assertEqual(self.query.call_args_list[0].args, arch_query)
        self.launch.assert_called_once()
        argv = self.launch.call_args.args[0]
        self.assertFalse(Path(argv[argv.index("--amd64-peer") + 1]).parent.exists())
        record = json.loads(self.report.read_bytes())
        self.assertEqual(record["source_sha"], SHA)
        self.assertEqual(record["platform"], "opensuse-tumbleweed-i586")
        self.assertEqual(record["checks"], {"cross-arch-link": "passed"})
        self.assertEqual(
            record["elf32_sha256"], hashlib.sha256(self.runtime.read_bytes()).hexdigest()
        )
        self.assertEqual(record["elf64_sha256"], hashlib.sha256(self.peer.read_bytes()).hexdigest())
        self.assertEqual(
            record["packages"],
            {"liner-notes": "liner-notes", "liner-notes-link": "liner-notes-link"},
        )


class ArchiveTests(unittest.TestCase):
    def archive(self, folder, member_name="ci/test.py", link=False):
        path = Path(folder) / "source.tar.gz"
        with tarfile.open(path, "w:gz") as tar:
            info = tarfile.TarInfo(member_name)
            if link:
                info.type = tarfile.SYMTYPE
                info.linkname = "/etc/passwd"
                tar.addfile(info)
            else:
                info.size = 4
                info.mode = 0o755
                tar.addfile(info, io.BytesIO(b"test"))
        return hashlib.sha256(path.read_bytes()).hexdigest()

    def test_archive_checksum_and_non_overwriting_extraction(self):
        with tempfile.TemporaryDirectory() as folder:
            digest = self.archive(folder)
            with self.assertRaises(ValueError):
                unpack(folder, "0" * 64, SHA)
            unpack(folder, digest, SHA)
            self.assertEqual((Path(folder) / "source/ci/test.py").read_bytes(), b"test")
            self.assertEqual((Path(folder) / "source/.ci-source-sha").read_text().strip(), SHA)
            with self.assertRaises(FileExistsError):
                unpack(folder, digest, SHA)

    def test_archive_rejects_traversal_absolute_and_links(self):
        for name, link in (("../escape", False), ("/escape", False), ("link", True)):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as folder:
                digest = self.archive(folder, name, link)
                with self.assertRaises(ValueError):
                    unpack(folder, digest, SHA)


@unittest.skipUnless(
    os.name == "posix", "Native worker uses POSIX process groups and select on pipes"
)
class ProcessTests(unittest.TestCase):
    def test_same_host_lock_rejects_overlap_and_releases_after_failure(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "native.lock"
            with self.assertRaisesRegex(RuntimeError, "simulated"):
                with host_lock(path):
                    with self.assertRaises(BlockingIOError), host_lock(path):
                        self.fail("A second run acquired the host lock")
                    raise RuntimeError("simulated worker failure")
            with host_lock(path):
                pass

    def launch(self, commands, timeout=8, lease=2):
        code = (
            "import sys,json; sys.path.insert(0,sys.argv[1]); from native_remote import run_commands; "
            "run_commands(json.loads(sys.argv[2]),0,float(sys.argv[3]),float(sys.argv[4]))"
        )
        return subprocess.Popen(
            [
                sys.executable,
                "-u",
                "-c",
                code,
                str(ROOT / "ci"),
                json.dumps(commands),
                str(timeout),
                str(lease),
            ],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        )

    def test_success_failure_and_split_heartbeat(self):
        for command, expected in (
            ("import time; time.sleep(.5)", True),
            ("raise SystemExit(7)", False),
        ):
            process = self.launch([[sys.executable, "-c", command]])
            process.stdin.write(b"al")
            process.stdin.flush()
            time.sleep(0.1)
            process.stdin.write(b"ive\n")
            process.stdin.flush()
            finish_worker(self, process, expected)

    def test_timeout_and_lost_heartbeat_stop_work(self):
        command = [[sys.executable, "-c", "import time; time.sleep(30)"]]
        for timeout, lease, message in ((0.6, 5, "timed out"), (8, 0.6, "heartbeat expired")):
            process = self.launch(command, timeout, lease)
            process.stdin.write(b"alive\n")
            process.stdin.flush()
            self.assertIn(message, finish_worker(self, process, False))

    def test_disconnect_reaps_child_process_group(self):
        with tempfile.TemporaryDirectory() as folder:
            marker = Path(folder) / "child.pid"
            code = (
                "import subprocess,sys,time; from pathlib import Path; "
                "p=subprocess.Popen([sys.executable,'-c','import time; time.sleep(30)']); "
                "Path(sys.argv[1]).write_text(str(p.pid)); time.sleep(30)"
            )
            process = self.launch([[sys.executable, "-c", code, str(marker)]])
            process.stdin.write(b"alive\n")
            process.stdin.flush()
            limit = time.monotonic() + 5
            while not marker.exists() and time.monotonic() < limit:
                time.sleep(0.05)
            self.assertTrue(marker.exists())
            child = int(marker.read_text())
            process.stdin.close()
            self.assertIn("Runner disconnected", finish_worker(self, process, False))
            status = subprocess.run(
                ["ps", "-o", "stat=", "-p", str(child)], capture_output=True, text=True
            ).stdout.strip()
            self.assertTrue(not status or status.startswith("Z"), "Child still running: " + status)

    def test_runner_cancellation_closes_worker_input(self):
        with tempfile.TemporaryDirectory() as folder:
            log = Path(folder) / "supervisor.log"
            stopped = threading.Event()
            timer = threading.Timer(0.5, stopped.set)
            timer.start()
            # A synthetic SSH command which exits after the supervisor closes stdin.
            command = [
                sys.executable,
                "-c",
                "import sys; sys.stdin.read(); print('EOF cleanup complete')",
            ]
            try:
                with log.open("wb") as stream, self.assertRaisesRegex(RuntimeError, "cancelled"):
                    supervise(command, stream, stopped)
            finally:
                timer.cancel()
            self.assertIn("EOF cleanup complete", log.read_text())


if __name__ == "__main__":
    unittest.main(verbosity=2)
