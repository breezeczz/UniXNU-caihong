"""Exercise survey lease and target invariants without physical device access."""

import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import pad_device_lease as lease
import pad_porting_survey as survey


class PortingSurvey(unittest.TestCase):
    def test_registered_runner(self):
        self.assertEqual(lease.RUNNERS["survey"], Path(survey.__file__).name)

    def test_every_child_selects_serial_and_inherits_descriptor(self):
        with tempfile.TemporaryFile() as lock, patch.object(survey.subprocess, "run") as invoke:
            survey.invoke("tablet123", ["shell", "getconf", "PAGE_SIZE"], lock)
            self.assertEqual(invoke.call_args.args[0],
                             ["adb", "-s", "tablet123", "shell", "getconf", "PAGE_SIZE"])
            self.assertEqual(invoke.call_args.kwargs["pass_fds"], (lock.fileno(),))
            self.assertEqual(invoke.call_args.kwargs["env"][lease.LOCK_FD_ENV], str(lock.fileno()))
            self.assertEqual(invoke.call_args.kwargs["env"]["ANDROID_SERIAL"], "tablet123")

    def test_wrong_hardware_stops_before_collecting_inputs(self):
        with tempfile.TemporaryDirectory() as directory, tempfile.TemporaryFile() as lock, \
             patch.object(survey, "bound_serial", return_value="tablet123"), \
             patch.object(survey, "invoke", return_value=subprocess.CompletedProcess([], 0, b"other\n", b"")) as invoke:
            output = Path(directory) / "capture"
            with self.assertRaisesRegex(RuntimeError, "not the expected"):
                survey.survey(output, lock)
            self.assertFalse(output.exists())
            self.assertTrue(all(call.args[1][:2] == ["shell", "getprop"]
                                for call in invoke.call_args_list))

    def test_runner_refuses_access_without_service_descriptor(self):
        env = dict(os.environ)
        env.pop(lease.LOCK_FD_ENV, None)
        result = subprocess.run([sys.executable, survey.__file__, "--output", "/unused"],
                                capture_output=True, text=True, env=env)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(lease.LOCK_FD_ENV, result.stderr)

    def test_queries_are_read_only(self):
        allowed = {"cat", "getconf", "uname", "ls", "wm", "pm"}
        for arguments in survey.QUERIES.values():
            self.assertIn(arguments[0], {"shell", "exec-out"})
            self.assertIn(arguments[1], allowed)
            if arguments[1] == "pm":
                self.assertEqual(arguments, ["shell", "pm", "list", "features"])
            if arguments[1] == "wm":
                self.assertEqual(len(arguments), 3)
                self.assertIn(arguments[2], {"size", "density"})

    def test_privileged_commands_are_only_fixed_cat_reads(self):
        self.assertEqual(set(survey.root_queries()), set(survey.ROOT_READS))
        for name, command in survey.root_queries().items():
            self.assertEqual(command[:2], ["shell", "-T"])
            root_command = shlex.split(command[2])
            self.assertEqual(root_command[:2], ["su", "-c"])
            self.assertEqual(shlex.split(root_command[2]), ["cat", survey.ROOT_READS[name]])

    def test_zero_exit_cannot_establish_a_device_tree(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            self.assertIsNotNone(survey.capture_problem("fdt", b"cat: Permission denied\n", output))
            self.assertIsNotNone(survey.capture_problem("device-tree", b"0 files pulled\n", output))
            truncated = struct.pack(">II", 0xd00dfeed, 80) + bytes(32)
            self.assertIsNotNone(survey.capture_problem("root-fdt", truncated, output))
            self.assertIsNone(survey.capture_problem("root-fdt", struct.pack(">II", 0xd00dfeed, 40) + bytes(32), output))

    def test_numeric_error_text_is_not_a_page_size(self):
        self.assertIsNotNone(survey.capture_problem("page-size", b"getconf: not found", Path("/unused")))
        self.assertIsNone(survey.capture_problem("page-size", b"4096\n", Path("/unused")))


if __name__ == "__main__":
    unittest.main()
