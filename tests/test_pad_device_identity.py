"""Verify tablet selection and descriptor isolation without touching devices."""

import fcntl
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import pad_device_identity as identity
import pad_device_lease as lease
import pad_device_runner as runner
import pad_lease_battery as battery


class TabletIdentity(unittest.TestCase):
    def setUp(self):
        self.config = {"device_key": "unixnupad", "adb_serial": None,
                       "fastboot_serial": None, "excluded_serials": []}

    def test_discovery_selects_tablet_among_phone_and_tablet(self):
        serial, transports = runner.select_device({"adb": [
            {"serial": "ea5d37f8", "state": "device"},
            {"serial": "tablet123", "state": "device"},
        ]}, self.config)
        self.assertEqual(serial, "tablet123")
        self.assertEqual(transports["adb"]["state"], "device")

    def test_ambiguous_or_missing_tablet_is_rejected(self):
        for records in ([], [{"serial": "ea5d37f8"}],
                        [{"serial": "tablet123"}, {"serial": "another456"}]):
            with self.assertRaisesRegex(RuntimeError, "expected one"):
                runner.select_device({"adb": records}, self.config)

    def test_bound_tablet_never_falls_back_to_other_connected_device(self):
        self.config["adb_serial"] = "tablet123"
        with self.assertRaisesRegex(RuntimeError, "bound tablet is not connected"):
            runner.select_device({"adb": [{"serial": "other456"}]}, self.config)

    def test_phone_and_network_serial_cannot_be_bound(self):
        for serial in ("ea5d37f8", "XIGUADBG001", "192.168.1.2:5555", "", None):
            with self.assertRaises(RuntimeError):
                identity.validate_serial(serial, self.config)

    def test_unconfigured_battery_never_calls_adb(self):
        with patch.object(battery, "load_identity", return_value=self.config), \
             patch.object(battery.subprocess, "run") as invoke:
            self.assertIsNone(battery.sample_android_battery())
            invoke.assert_not_called()

    def test_battery_reads_only_configured_tablet(self):
        self.config["adb_serial"] = "tablet123"
        with patch.object(identity, "load_identity", return_value=self.config), \
             patch.object(battery, "load_identity", return_value=self.config), \
             patch.object(battery.subprocess, "run") as invoke:
            invoke.return_value = subprocess.CompletedProcess([], 0, "level: 82\nscale: 100\n", "")
            self.assertEqual(battery.sample_android_battery(), 82)
            self.assertEqual(invoke.call_args.args[0],
                             ["adb", "-s", "tablet123", "shell", "dumpsys", "battery"])

    def test_commands_cannot_override_bound_serial(self):
        with patch.object(runner, "bound_serial", return_value="tablet123"):
            self.assertEqual(runner.device_argv("adb", ["shell", "getprop", "ro.product.model"]),
                             ["adb", "-s", "tablet123", "shell", "getprop", "ro.product.model"])
            for args in (["getvar", "product", "-s", "ea5d37f8"],
                         ["getvar", "product", "-sea5d37f8"],
                         ["getvar", "product", "--serial=ea5d37f8"],
                         ["devices"], ["-s", "ea5d37f8", "getvar", "product"]):
                with self.assertRaises(RuntimeError):
                    runner.device_argv("fastboot", args)

    def test_runner_refuses_access_without_service_descriptor(self):
        script = Path(runner.__file__)
        environment = dict(os.environ)
        environment.pop(lease.LOCK_FD_ENV, None)
        result = subprocess.run([sys.executable, str(script), "identify", "--output", "/unused"],
                                capture_output=True, text=True, env=environment)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(lease.LOCK_FD_ENV, result.stderr)

    def test_phone_descriptor_cannot_grant_tablet_access(self):
        with tempfile.TemporaryDirectory() as temporary:
            phone, tablet = [Path(temporary) / name for name in ("phone.lock", "tablet.lock")]
            phone.touch()
            tablet.touch()
            with phone.open("r+") as owner:
                fcntl.flock(owner, fcntl.LOCK_EX)
                descriptor = os.dup(owner.fileno())
                with patch.dict(os.environ, {lease.LOCK_FD_ENV: str(descriptor)}):
                    with self.assertRaisesRegex(RuntimeError, "does not identify"):
                        lease.inherited_lease(tablet)


if __name__ == "__main__":
    unittest.main()
