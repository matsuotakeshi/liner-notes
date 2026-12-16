"""Test the fixed RPM acceptance boundary without root, RPM or SELinux."""

import importlib.util
import json
from pathlib import Path
import re
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, call, patch

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('selinux_rpm_root', ROOT / 'ci/selinux_rpm_root.py')
helper = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(helper)
SHA = 'a' * 40
IDENTITY = 'liner-notes-selinux-0.3.1-2.el10.noarch'
DIGEST = '1' * 64
CHECKS = [
    {
        'bbs': 'Telnet/articles/mail/SQLite restart',
        'door': 'PTY/normal/abnormal/disconnect/MAC denial',
    },
    {
        'ssh': 'password/key, pinned host, articles/mail, UTF-8, exec denial, Door lifecycle and key-label MAC denial'
    },
    {'web': 'HTTP login/article and original-data MAC denial'},
    {'link': 'signed TLS import/export, dedicated domain, TLS rotation'},
    {'transfer': 'real ZMODEM upload/download byte equality'},
    {'admin': 'logical backup, verification, export and structured restore'},
    {
        'door_broker': 'systemd + Enforcing identity/lifecycle/revocation/PTY/persistence/crash refusal'
    },
]


class PackageAcceptanceTests(unittest.TestCase):
    def test_namespace_masks_every_path_relabelled_by_the_candidate(self):
        spec = (ROOT / 'linux/selinux/liner-notes-selinux.spec').read_text(encoding='utf-8')
        loops = re.findall(r'for p in (.*?); do', spec, re.DOTALL)
        self.assertEqual(len(loops), 2)
        for block in loops:
            self.assertEqual(
                set(re.findall(r'/usr/[\w/-]+', block)), {p.as_posix() for p in helper.ENTRYPOINTS}
            )

    def test_entrypoint_without_known_package_owner_is_rejected(self):
        api = Mock()
        api.command.return_value.stdout = 'site-local-tool\n'
        with (
            patch.object(helper.os.path, 'lexists', return_value=True),
            self.assertRaisesRegex(ValueError, 'Unknown owner'),
        ):
            helper.original_entrypoints(api)

    def test_private_mounts_and_original_namespace_restored_on_scriptlet_failure(self):
        api = Mock()
        libc = Mock()
        libc.unshare.return_value = 0
        libc.setns.return_value = 0
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            with (
                patch.object(helper, 'original_entrypoints', return_value={}) as probes,
                patch.object(helper.ctypes, 'CDLL', return_value=libc),
                patch.object(helper.os, 'O_CLOEXEC', 0, create=True),
                patch.object(helper.os, 'open', return_value=73),
                patch.object(helper.shutil, 'rmtree', side_effect=lambda path: path.rmdir()),
                patch.object(helper.os, 'close') as close,
            ):
                with self.assertRaisesRegex(RuntimeError, 'scriptlet'):
                    with helper.protected_entrypoints(api, work):
                        api.command.assert_called_once_with(
                            '/usr/bin/mount', '--make-rprivate', '/'
                        )
                        raise RuntimeError('scriptlet')
                libc.setns.assert_called_once_with(73, 0x00020000)
                close.assert_called_with(73)
                self.assertEqual(probes.call_count, 2)
                self.assertFalse((work / 'entrypoint-masks').exists())

    def test_missing_private_propagation_stops_before_rpm(self):
        api = Mock()
        libc = Mock()
        libc.unshare.return_value = 0
        libc.setns.return_value = 0
        api.command.side_effect = subprocess.CalledProcessError(1, 'mount')
        with (
            tempfile.TemporaryDirectory() as tmp,
            patch.object(helper, 'original_entrypoints', return_value={}),
            patch.object(helper.ctypes, 'CDLL', return_value=libc),
            patch.object(helper.os, 'O_CLOEXEC', 0, create=True),
            patch.object(helper.os, 'open', return_value=73),
            patch.object(helper.os, 'close'),
            self.assertRaises(subprocess.CalledProcessError),
        ):
            with helper.protected_entrypoints(api, Path(tmp)):
                self.fail('A package transaction must not begin')
        libc.setns.assert_called_once()

    def test_proof_requires_all_observed_workloads_and_denials(self):
        def log(rows):
            return json.dumps({'fixture': 'temporary', 'checks': rows})

        valid = helper.checked_workloads(log(CHECKS))
        self.assertEqual(len(valid['allow_checks']), 7)
        self.assertEqual(len(valid['deny_checks']), 4)
        for invalid in (
            '',
            log(CHECKS) + '\n' + log(CHECKS),
            log(CHECKS[:-1]),
            log([{'web': 'HTTP login/article'} if 'web' in row else row for row in CHECKS]),
        ):
            with self.subTest(invalid=invalid[:25]), self.assertRaises(ValueError):
                helper.checked_workloads(invalid)

    def test_existing_module_or_files_prevent_rpm_transaction(self):
        api = Mock()
        api.command.return_value.stdout = 'rpm-4.20.x86_64\n'
        with patch.object(helper.os.path, 'lexists', return_value=False):
            api.installed_modules.return_value = '400 liner_notes pp\n'
            with self.assertRaisesRegex(ValueError, 'Pre-existing'):
                helper.clean_target(api)
        api.installed_modules.return_value = ''
        with patch.object(
            helper.os.path, 'lexists', side_effect=lambda path: path == helper.LABEL_TOOL
        ):
            with self.assertRaisesRegex(ValueError, 'Pre-existing'):
                helper.clean_target(api)
        self.assertFalse(any('-e' in c.args for c in api.command.call_args_list))

    def test_reinstall_requires_fresh_and_post_workload_identity(self):
        api = Mock()
        api.current_main.return_value = SHA
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            rpm = work / 'candidate.rpm'
            rpm.write_bytes(b'candidate')
            with (
                patch.object(helper, 'clean_target'),
                patch.object(helper, 'cleanup') as cleanup,
                patch.object(helper, 'run_policy_rpm') as transaction,
                patch.object(helper, 'verify_installed') as installed,
                patch.object(helper, 'service_checks', return_value={'seen': True}) as workloads,
            ):
                result = helper.accept(api, SHA, work, work, rpm, IDENTITY, DIGEST)
            self.assertEqual(
                transaction.call_args_list,
                [
                    call(api.ENV, '-i', rpm),
                    call(api.ENV, '-U', '--replacepkgs', rpm),
                    call(api.ENV, '-e', helper.NAME),
                ],
            )
            self.assertEqual(installed.call_count, 3)
            workloads.assert_called_once_with(api, work, work)
            cleanup.assert_called_once_with(api, work, rpm, IDENTITY, DIGEST)
            self.assertTrue(
                all(result[k] for k in ('fresh_install', 'rpm_reinstall', 'rpm_removed', 'seen'))
            )
            self.assertNotIn('rpm_upgrade', result)

    def test_unsuccessful_scriptlet_is_not_acceptance(self):
        api = Mock()
        api.current_main.return_value = SHA
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            rpm = work / 'candidate.rpm'
            rpm.write_bytes(b'candidate')
            with (
                patch.object(helper, 'clean_target'),
                patch.object(helper, 'cleanup') as cleanup,
                patch.object(helper, 'run_policy_rpm') as transaction,
                patch.object(
                    helper, 'verify_installed', side_effect=ValueError('missing active module')
                ),
                patch.object(helper, 'service_checks') as services,
                self.assertRaises(ValueError),
            ):
                helper.accept(api, SHA, work, work, rpm, IDENTITY, DIGEST)
            cleanup.assert_called_once()
            services.assert_not_called()
            transaction.assert_called_once_with(api.ENV, '-i', rpm)

    def test_rpm_failure_in_each_native_phase_prevents_acceptance(self):
        api = Mock()
        api.ENV = {'LC_ALL': 'ja_JP.UTF-8'}
        api.current_main.return_value = SHA
        success = subprocess.CompletedProcess(['rpm'], 0, '', '')
        warning = 'warning: %postun(liner-notes-selinux) scriptlet failed, exit status 1'
        cases = [
            (subprocess.CompletedProcess(['rpm'], 0, '', warning), helper.RpmScriptletError),
            (subprocess.CompletedProcess(['rpm'], 0, warning, ''), helper.RpmScriptletError),
            (subprocess.CompletedProcess(['rpm'], 1, '', 'error'), subprocess.CalledProcessError),
        ]
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            rpm = work / 'candidate.rpm'
            rpm.write_bytes(b'candidate')
            for phase in range(3):
                for failure, error in cases:
                    with (
                        self.subTest(phase=phase, error=error),
                        patch.object(helper, 'clean_target'),
                        patch.object(helper, 'cleanup') as cleanup,
                        patch.object(helper, 'verify_installed'),
                        patch.object(helper, 'service_checks', return_value={}),
                        patch.object(
                            helper.subprocess, 'run', side_effect=[success] * phase + [failure]
                        ) as run,
                        self.assertRaises(error),
                    ):
                        helper.accept(api, SHA, work, work, rpm, IDENTITY, DIGEST)
                    cleanup.assert_called_once()
                    self.assertEqual(run.call_count, phase + 1)
                    self.assertEqual(run.call_args.kwargs['env']['LC_ALL'], 'C')

    def test_residual_module_cleanup_requires_extracted_bytes(self):
        api = Mock()
        api.command.return_value.stdout = ''
        target = Path('example')
        with (
            patch.object(helper, 'installed', return_value=set()),
            patch.object(helper, 'policy_modules', return_value=[['200', 'liner_notes', 'pp']]),
            patch.object(helper, 'loaded_digest', return_value='wrong'),
            self.assertRaisesRegex(RuntimeError, 'ownership uncertain'),
        ):
            helper.cleanup(api, target, target, IDENTITY, DIGEST)
        self.assertEqual(api.command.call_args_list, [call('/usr/bin/ps', '-eZ')])

    def test_unrelated_or_running_state_is_preserved(self):
        api = Mock()
        api.command.return_value.stdout = 'system_u:system_r:liner_notes_web_t:s0 141\n'
        with self.assertRaisesRegex(RuntimeError, 'Confined process remains'):
            helper.cleanup(api, Path('.'), Path('file'), IDENTITY, DIGEST)
        api.command.return_value.stdout = ''
        with (
            patch.object(helper, 'installed', return_value={'another-release'}),
            self.assertRaisesRegex(RuntimeError, 'identity changed'),
        ):
            helper.cleanup(api, Path('.'), Path('file'), IDENTITY, DIGEST)
        self.assertNotIn(call(helper.RPM, '-e', helper.NAME), api.command.call_args_list)

    def test_erase_scriptlet_failure_rechecks_ownership_and_recovers_orphan(self):
        api = Mock()
        api.command.return_value.stdout = ''
        failure = helper.RpmScriptletError('failed %postun')
        with (
            patch.object(helper, 'installed', side_effect=[{IDENTITY}, set(), set()]),
            patch.object(helper, 'run_policy_rpm', side_effect=failure) as erase,
            patch.object(helper, 'verify_rpm_header') as header,
            patch.object(helper, 'policy_modules', return_value=[['200', 'liner_notes', 'pp']]),
            patch.object(helper, 'loaded_digest', return_value=DIGEST) as loaded,
            patch.object(helper, 'clean_target') as clean,
            self.assertRaises(helper.RpmScriptletError) as raised,
        ):
            helper.cleanup(api, Path('.'), Path('candidate.rpm'), IDENTITY, DIGEST)
        self.assertIs(raised.exception, failure)
        erase.assert_called_once_with(api.ENV, '-e', helper.NAME)
        header.assert_called_once()
        self.assertEqual(loaded.call_count, 2)
        self.assertIn(
            call(helper.MODULE, '-X', '200', '-r', 'liner_notes'), api.command.call_args_list
        )
        clean.assert_called_once_with(api)

    def test_same_nevra_different_header_is_refused(self):
        api = Mock()
        api.command.side_effect = [
            SimpleNamespace(stdout='1' * 64),
            SimpleNamespace(stdout='2' * 64),
        ]
        with self.assertRaises(ValueError):
            helper.verify_rpm_header(api, Path('candidate.rpm'))


if __name__ == '__main__':
    unittest.main()
