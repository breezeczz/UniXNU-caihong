"""Exercise Codex lease handoff with a temporary lock and no phone commands."""

from concurrent.futures import ThreadPoolExecutor
import fcntl
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch


SCRIPTS = Path(__file__).resolve().parents[1] / "scripts"
sys.path.insert(0, str(SCRIPTS))
import pad_device_lease as lease
import pad_lease_battery as battery


class DeviceLease(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.lock = self.root / "device-session.lock"
        self.lock.touch()
        self.request = {"wait_until": time.monotonic() + 4, "claim_seconds": 2}
        lease.set_status(self.root, "waiting")
        sample = patch.object(battery, "sample_android_battery", return_value=None)
        self.addCleanup(sample.stop)
        self.sample = sample.start()

    def status(self):
        return lease.read_json(self.root / "status.json")

    def assert_released(self):
        with self.lock.open("r+") as other:
            fcntl.flock(other, fcntl.LOCK_EX | fcntl.LOCK_NB)

    def test_contended_lock_is_held_during_wake_and_runner(self):
        notified = threading.Event()
        command = """
import sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
from pad_device_lease import inherited_lease
with inherited_lease(Path(sys.argv[2])):
    print('inherited the shared device lock')
"""
        self.request["argv"] = [sys.executable, "-c", command, str(SCRIPTS), str(self.lock)]
        def notify(*_):
            notified.set()
            return True

        with ThreadPoolExecutor(max_workers=1) as worker, patch.object(lease, "wake", side_effect=notify):
            with self.lock.open("r+") as other:
                fcntl.flock(other, fcntl.LOCK_EX)
                result = worker.submit(lease.wait_for_device, self.root, self.request, self.lock)
                self.assertFalse(notified.wait(0.35))
                self.assertEqual(self.status()["phase"], "waiting")
            self.assertTrue(notified.wait(2))
            self.assertEqual(self.status()["phase"], "offered")
            with self.lock.open("r+") as other:
                with self.assertRaises(BlockingIOError):
                    fcntl.flock(other, fcntl.LOCK_EX | fcntl.LOCK_NB)
            lease.decide(self.root, "claim", {"offered"})
            result.result(timeout=4)
        self.assertEqual(self.status(), {"phase": "finished", "exit_code": 0})
        self.assertIn("inherited the shared device lock", (self.root / "runner.log").read_text())
        self.assert_released()

    def test_wait_expiry_and_cancellation_do_not_wake(self):
        with self.lock.open("r+") as other, patch.object(lease, "wake") as wake:
            fcntl.flock(other, fcntl.LOCK_EX)
            self.request["wait_until"] = time.monotonic() + 0.05
            lease.wait_for_device(self.root, self.request, self.lock)
            self.assertEqual(self.status()["phase"], "wait_expired")
            self.request["wait_until"] = time.monotonic() + 1
            lease.set_status(self.root, "waiting")
            lease.decide(self.root, "cancel", {"waiting"})
            lease.wait_for_device(self.root, self.request, self.lock)
            self.assertEqual(self.status()["phase"], "cancelled")
            wake.assert_not_called()

    def test_unclaimed_offer_releases_lease(self):
        self.request["claim_seconds"] = 0.05
        with patch.object(lease, "wake") as wake:
            lease.wait_for_device(self.root, self.request, self.lock)
        wake.assert_called_once()
        self.assertEqual(self.status()["phase"], "claim_expired")
        self.assert_released()

    def test_failed_wake_releases_lease_without_starting_runner(self):
        self.request.update(node="node", socket="fixture.sock", thread="thread-1",
                            goal=None, claim_command="claim fixture")
        failure = subprocess.CompletedProcess([], 1, "", "could not resume thread")
        with patch.object(lease.subprocess, "run", return_value=failure) as invoke:
            with self.assertRaisesRegex(RuntimeError, "could not resume"):
                lease.wait_for_device(self.root, self.request, self.lock)
        self.assertIn('"threadId": "thread-1"', invoke.call_args.kwargs["input"])
        self.assertFalse((self.root / "runner.log").exists())
        self.assert_released()

    def test_busy_chat_releases_lock_before_retry(self):
        def wake(*_):
            if ready.is_set():
                return True
            busy.set()
            return False

        ready, busy = threading.Event(), threading.Event()
        self.request["claim_seconds"] = 0.05
        with ThreadPoolExecutor(max_workers=1) as worker, patch.object(lease, "wake", side_effect=wake):
            result = worker.submit(lease.wait_for_device, self.root, self.request, self.lock)
            self.assertTrue(busy.wait(2))
            while self.status()["phase"] != "waiting" and not result.done():
                time.sleep(0.01)
            self.assert_released()
            ready.set()
            result.result(timeout=4)
        self.assertEqual(self.status()["phase"], "claim_expired")

    def test_claim_and_cancel_are_mutually_exclusive(self):
        lease.set_status(self.root, "offered")
        lease.decide(self.root, "claim", {"offered"})
        with self.assertRaisesRegex(RuntimeError, "already has a claim"):
            lease.decide(self.root, "cancel", {"offered"})
        self.assertEqual(lease.decision(self.root), "claim")

    def test_expired_request_keeps_goal_for_next_grant(self):
        thread = "fixture-chat"
        goal = {"createdAt": 123, "objective": "Test the device"}
        goal_record = self.root / f"{thread}.goal.json"

        def request(name):
            directory = self.root / name
            directory.mkdir()
            (directory / "request.json").write_text(json.dumps({"thread": thread, "claim_command": "claim fixture"}))
            return directory

        def expire(directory, _):
            lease.set_status(directory, "wait_expired")

        with patch.object(lease, "codex_control", return_value={"goal": goal}) as control, \
             patch.object(lease, "wait_for_device", side_effect=expire):
            lease.worker(request("first"))
            control.assert_called_once()
            self.assertEqual(control.call_args.kwargs, {"savedGoal": None})
        self.assertEqual(lease.read_json(goal_record), goal)

        def grant(directory, registered):
            self.assertTrue(lease.wake(directory, registered))

        with patch.object(lease, "codex_control", side_effect=[{"goal": goal}, {"phase": "started"}]) as control, \
             patch.object(lease, "wait_for_device", side_effect=grant):
            lease.worker(request("second"))
            self.assertEqual([call.args[1] for call in control.call_args_list], ["pause", "wake"])
            self.assertEqual([call.kwargs["savedGoal"] for call in control.call_args_list], [goal, goal])
        self.assertFalse(goal_record.exists())

    def test_existing_worker_rejects_second_submission_with_request_id(self):
        thread = "fixture-chat"
        directory = self.root / "original-request"
        directory.mkdir()
        (directory / "request.json").write_text(json.dumps({"thread": thread}))
        with (self.root / f"{thread}.lock").open("a+") as guard:
            fcntl.flock(guard, fcntl.LOCK_EX)
            with patch.object(lease, "current_thread", return_value=thread), \
                 patch.object(lease, "start_request") as start:
                for phase in ("pausing", "waiting", "offered", "running"):
                    lease.set_status(directory, phase)
                    with self.assertRaisesRegex(RuntimeError, f"original-request .*{phase}"):
                        lease.submit(self.root, None)
                start.assert_not_called()
        with lease.submission_slot(self.root, thread):
            pass

    def test_concurrent_submission_waits_for_worker_startup(self):
        thread = "fixture-chat"
        starting = threading.Event()
        proceed = threading.Event()
        registered = threading.Event()
        release = threading.Event()
        directory = self.root / "first-request"
        directory.mkdir()
        (directory / "request.json").write_text(json.dumps({"thread": thread}))

        def hold_worker_slot():
            self.assertTrue(starting.wait(2))
            self.assertTrue(proceed.wait(2))
            with (self.root / f"{thread}.lock").open("a+") as guard:
                fcntl.flock(guard, fcntl.LOCK_EX)
                lease.set_status(directory, "waiting")
                registered.set()
                self.assertTrue(release.wait(2))

        def first_submit():
            with lease.submission_slot(self.root, thread):
                starting.set()
                self.assertTrue(registered.wait(2))

        def second_submit():
            with self.assertRaisesRegex(RuntimeError, "first-request"):
                with lease.submission_slot(self.root, thread):
                    self.fail("duplicate entered the submission slot")

        with ThreadPoolExecutor(max_workers=3) as pool:
            worker = pool.submit(hold_worker_slot)
            first = pool.submit(first_submit)
            try:
                self.assertTrue(starting.wait(2))
                second = pool.submit(second_submit)
                proceed.set()
                first.result(timeout=2)
                second.result(timeout=2)
            finally:
                release.set()
            worker.result(timeout=2)

    def test_submitter_exit_checks_for_live_starting_worker(self):
        thread = "fixture-chat"
        directory = self.root / "starting-request"
        directory.mkdir()
        (directory / "request.json").write_text(json.dumps({"thread": thread}))
        lease.set_status(directory, "pausing")
        with patch.object(lease.subprocess, "run") as systemctl:
            systemctl.return_value = subprocess.CompletedProcess([], 0, "active\n", "")
            with self.assertRaisesRegex(RuntimeError, "starting-request .*pausing"):
                with lease.submission_slot(self.root, thread):
                    self.fail("a worker is still starting")
            systemctl.return_value = subprocess.CompletedProcess([], 0, "inactive\n", "")
            with lease.submission_slot(self.root, thread):
                pass

    def test_battery_parser_checks_level_and_scale(self):
        self.assertEqual(battery.battery_level("  level: 14\n  scale: 100\n"), 14)
        self.assertEqual(battery.battery_level("  level: 15\n  scale: 100\n"), 15)
        for output in ("", "level: 4\nscale: 10\n", "level: 130\nscale: 100\n",
                       "level: 2\nlevel: 8\nscale: 100\n"):
            self.assertIsNone(battery.battery_level(output))

    def test_low_battery_before_grant_cancels_the_shared_queue(self):
        queue = self.root / "queue"
        queue.mkdir()
        for phase in ("waiting", "pausing", "offered", "running", "finished"):
            directory = queue / phase
            directory.mkdir()
            lease.set_status(directory, phase)
            (directory / "request.json").write_text(json.dumps(
                {"thread": phase, "node": "node", "socket": "fixture"}))
        battery.record_decision(queue / "offered", "claim")
        self.sample.return_value = 14
        with patch.object(battery, "codex_control", return_value={}) as control, \
             patch.object(lease, "wake") as wake:
            lease.wait_for_device(queue / "waiting", self.request, self.lock)
        self.assertEqual({call.args[0]["thread"] for call in control.call_args_list},
                         {"waiting", "pausing", "offered", "running", "finished"})
        self.assertEqual(lease.decision(queue / "pausing"), "cancel")
        self.assertEqual(lease.decision(queue / "offered"), "claim")
        self.assertIsNone(lease.decision(queue / "running"))
        self.assertEqual(lease.read_json(queue / "waiting" / "status.json")["phase"], "cancelled")
        wake.assert_not_called()
        self.assert_released()

    def test_battery_cutoff_stays_blocked_until_a_fresh_80_percent_reading(self):
        # Upgrade an existing state file recorded at the original cutoff.
        battery.write_json(self.root / "battery.json", {"percent": 14, "observed_at": 1})
        for level in (None, 15, 79, None):
            self.sample.return_value = level
            self.assertTrue(battery.update_battery(self.root))
            with self.assertRaisesRegex(RuntimeError, "at least 80%"):
                battery.reject_low_battery(self.root)

        for level in (80, 79, 15):
            self.sample.return_value = level
            self.assertFalse(battery.update_battery(self.root))
            battery.reject_low_battery(self.root)

        self.sample.return_value = 14
        self.assertTrue(battery.update_battery(self.root))

    def test_monitor_preserves_active_owner(self):
        queue = self.root / "queue"
        with self.lock.open("r+") as other:
            fcntl.flock(other, fcntl.LOCK_EX)
            battery.monitor(queue, self.lock)
        self.sample.assert_not_called()
        self.assertFalse((queue / "battery.json").exists())

    def test_low_battery_after_claim_stops_runner_before_start(self):
        queue = self.root / "queue"
        directory = queue / "request"
        directory.mkdir(parents=True)
        self.sample.side_effect = [15, 14]

        def claim(*_):
            lease.decide(directory, "claim", {"offered"})
            return True

        with patch.object(lease, "wake", side_effect=claim), \
             patch.object(lease.subprocess, "Popen") as runner:
            lease.wait_for_device(directory, self.request, self.lock)
        status = lease.read_json(directory / "status.json")
        self.assertEqual(status["phase"], "cancelled")
        self.assertIn("at least 80%", status["reason"])
        runner.assert_not_called()
        self.assert_released()


if __name__ == "__main__":
    unittest.main()
