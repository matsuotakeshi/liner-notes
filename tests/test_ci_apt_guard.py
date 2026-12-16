import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import call, patch


source = Path(__file__).resolve().parents[1] / "ci/host-maintenance/apt_ci_guard.py"
spec = importlib.util.spec_from_file_location("apt_ci_guard", source)
guard = importlib.util.module_from_spec(spec)
spec.loader.exec_module(guard)

UNITS = [guard.BROKER, "actions.runner.example.cicd.service"]
DPKG = [1, 2, 3]


class AptMaintenanceTests(unittest.TestCase):
    def setUp(self):
        workspace = self.enterContext(tempfile.TemporaryDirectory())
        self.state = Path(workspace) / "state.json"
        self.enterContext(patch.object(guard, "STATE", self.state))
        self.idle = self.enterContext(patch.object(guard, "require_idle"))
        self.systemctl = self.enterContext(patch.object(guard, "systemctl"))
        self.enterContext(patch.object(guard, "active_units", return_value=UNITS))
        self.freezer = self.enterContext(patch.object(guard, "freezer_state"))
        self.dpkg = self.enterContext(patch.object(guard, "dpkg_state", return_value=DPKG))
        self.wait_for_broker = self.enterContext(patch.object(guard, "wait_for_broker"))

    def enter_idle(self):
        self.freezer.side_effect = ["running", "running", "frozen", "frozen"]
        guard.enter()
        self.freezer.side_effect = None
        self.freezer.return_value = "frozen"

    def test_busy_ci_skips_without_freezing(self):
        self.idle.side_effect = guard.Busy("active CI")
        with self.assertRaises(guard.Busy):
            guard.enter()
        guard.leave()
        self.systemctl.assert_not_called()
        self.assertFalse(self.state.exists())

    def test_job_arriving_during_freeze_blocks_upgrade_and_releases_units(self):
        self.freezer.side_effect = ["running", "running", "frozen", "frozen", "frozen", "frozen"]
        self.idle.side_effect = [None, guard.Busy("active CI")]
        with self.assertRaises(guard.Busy):
            guard.enter()
        guard.leave()
        self.assertEqual(
            self.systemctl.call_args_list,
            [
                call("freeze", *UNITS),
                *(call("thaw", unit) for unit in UNITS),
            ],
        )
        self.assertFalse(self.state.exists())

    def test_no_package_change_thaws_without_restart(self):
        self.enter_idle()
        guard.leave()
        self.assertEqual(
            self.systemctl.call_args_list,
            [
                call("freeze", *UNITS),
                *(call("thaw", unit) for unit in UNITS),
            ],
        )

    def test_package_upgrade_restarts_broker_before_runners(self):
        self.enter_idle()
        self.dpkg.return_value = [1, 4, 3]
        self.freezer.return_value = "running"
        guard.leave()
        self.assertEqual(
            self.systemctl.call_args_list,
            [
                call("freeze", *UNITS),
                call("restart", UNITS[0]),
                call("restart", UNITS[1]),
            ],
        )
        self.wait_for_broker.assert_called_once()
        self.assertFalse(self.state.exists())

    def test_restart_failure_still_thaws_every_unit(self):
        self.enter_idle()
        self.dpkg.return_value = [1, 4, 3]
        self.systemctl.side_effect = [RuntimeError("restart failed"), None, None]
        with self.assertRaisesRegex(RuntimeError, "restart failed"):
            guard.leave()
        self.assertEqual(self.systemctl.call_args_list[-2:], [call("thaw", unit) for unit in UNITS])
        self.assertFalse(self.state.exists())

    def test_active_work_at_cleanup_skips_restart(self):
        self.enter_idle()
        self.dpkg.return_value = [1, 4, 3]
        self.idle.side_effect = guard.Busy("active CI")
        guard.leave()
        self.assertEqual(
            self.systemctl.call_args_list,
            [
                call("freeze", *UNITS),
                *(call("thaw", unit) for unit in UNITS),
            ],
        )


if __name__ == "__main__":
    unittest.main()
