#!/usr/bin/env python3
"""Queue a Codex continuation behind the shared unixnuPad device lease."""

import argparse
from contextlib import contextmanager
import fcntl
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import time
from uuid import UUID, uuid4

from pad_device_identity import LOCK
from pad_lease_battery import (
    battery_cancelled,
    blocked_on_battery,
    check_battery,
    codex_control,
    monitor,
    record_decision,
    reject_low_battery,
)


LOCK_FD_ENV = "UNIXNUPAD_DEVICE_LOCK_FD"
RUNNERS = {
    "device": "pad_device_runner.py",
    "survey": "pad_porting_survey.py",
}
SCRIPTS = Path(__file__).resolve().parent


def inherited_lease(path):
    """Take ownership of the descriptor passed by the waiting service."""
    lock = os.fdopen(int(os.environ.pop(LOCK_FD_ENV)), "a+")
    try:
        os.set_inheritable(lock.fileno(), False)
        if not os.path.samestat(os.fstat(lock.fileno()), path.stat()):
            raise RuntimeError("inherited descriptor does not identify the shared device lock")
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BaseException:
        lock.close()
        raise
    return lock


def read_json(path):
    return json.loads(path.read_text())


def set_status(directory, phase, **details):
    temporary = directory / ".status.json"
    temporary.write_text(json.dumps({"phase": phase, **details}) + "\n")
    temporary.replace(directory / "status.json")


def decision(directory):
    try:
        return (directory / "decision").read_text().strip()
    except FileNotFoundError:
        return None


def decide(directory, choice, phases):
    if read_json(directory / "status.json")["phase"] not in phases:
        raise RuntimeError(f"cannot {choice} the request in its current phase")
    try:
        record_decision(directory, choice)
    except FileExistsError:
        raise RuntimeError("request already has a claim or cancellation") from None


def wake(directory, request):
    message = (
        f"The unixnuPad device lock has been granted for request {directory.name}. "
        f"Claim it promptly by running {request['claim_command']}. "
        "This starts the runner registered by your previous turn. "
        "If the claim fails, inspect the request status and do not access the device for this grant."
    )
    result = codex_control(request, "wake", savedGoal=request["goal"], message=message)
    if result["phase"] == "busy":
        return False
    if result["phase"] != "started":
        raise RuntimeError("Codex did not confirm the wake turn")
    if request["goal"]:
        request["goal_record"].unlink(missing_ok=True)
    return True


def wait_for_device(directory, request, lock_path=LOCK):
    deadline = request["wait_until"]
    with lock_path.open("r+") as lock:
        while time.monotonic() < deadline:
            if decision(directory) == "cancel":
                set_status(directory, "cancelled")
                return
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                time.sleep(0.25)
                continue
            if decision(directory) == "cancel":
                set_status(directory, "cancelled")
                return
            if battery_cancelled(directory):
                return
            if decision(directory) == "cancel":
                set_status(directory, "cancelled")
                return
            set_status(directory, "offered")
            if wake(directory, request):
                break
            # The requesting turn has to finish before the grant can start a turn.
            fcntl.flock(lock, fcntl.LOCK_UN)
            set_status(directory, "waiting")
            time.sleep(0.5)
        else:
            set_status(directory, "wait_expired")
            return

        deadline = time.monotonic() + request["claim_seconds"]
        while time.monotonic() < deadline:
            choice = decision(directory)
            if choice == "cancel":
                set_status(directory, "cancelled")
                return
            if choice == "claim":
                if battery_cancelled(directory):
                    return
                break
            time.sleep(0.25)
        else:
            set_status(directory, "claim_expired")
            return

        env = dict(os.environ, **{LOCK_FD_ENV: str(lock.fileno())})
        with (directory / "runner.log").open("w") as log:
            with subprocess.Popen(request["argv"], env=env, pass_fds=(lock.fileno(),),
                                  stdout=log, stderr=subprocess.STDOUT) as runner:
                set_status(directory, "running", pid=runner.pid)
                code = runner.wait()
        check_battery(directory.parent)
    set_status(directory, "finished", exit_code=code)


def worker(directory):
    try:
        request = read_json(directory / "request.json")
        thread = request["thread"]
        with (directory.parent / f"{thread}.lock").open("a+") as guard:
            try:
                fcntl.flock(guard, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                raise RuntimeError("this chat already has a device request") from None
            if blocked_on_battery(directory):
                return
            if decision(directory) == "cancel":
                set_status(directory, "cancelled")
                return
            if blocked_on_battery(directory):
                return
            goal_record = directory.parent / f"{thread}.goal.json"
            saved = read_json(goal_record) if goal_record.exists() else None
            goal = codex_control(request, "pause", savedGoal=saved)["goal"]
            if goal:
                goal_record.write_text(json.dumps(goal) + "\n")
            else:
                goal_record.unlink(missing_ok=True)
            request.update(goal=goal, goal_record=goal_record)
            set_status(directory, "waiting")
            wait_for_device(directory, request)
    except (KeyError, OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
        set_status(directory, "failed", error=str(error))
        raise


def uuid_argument(value):
    try:
        return str(UUID(value))
    except (ValueError, AttributeError, TypeError):
        raise argparse.ArgumentTypeError("expected a UUID") from None


def current_thread():
    value = os.environ.get("CODEX_THREAD_ID")
    if not value:
        raise RuntimeError("run this command from the Codex chat (CODEX_THREAD_ID is missing)")
    return uuid_argument(value)


@contextmanager
def submission_slot(root, thread):
    """Serialize submissions through worker startup, using the shared runtime directory."""
    root.mkdir(mode=0o700, parents=True, exist_ok=True)
    with (root / f"{thread}.submit.lock").open("a+") as submit_guard:
        fcntl.flock(submit_guard, fcntl.LOCK_EX)
        with (root / f"{thread}.lock").open("a+") as worker_guard:
            busy = False
            try:
                fcntl.flock(worker_guard, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                busy = True
        for path in root.glob("*/status.json"):
            try:
                phase = read_json(path)["phase"]
                if phase not in {"pausing", "waiting", "offered", "running"}:
                    continue
                if read_json(path.with_name("request.json")).get("thread") != thread:
                    continue
            except FileNotFoundError:
                continue
            request_id = path.parent.name
            if not busy:
                if phase != "pausing":
                    continue
                # A submitter may have exited just after starting systemd.
                result = subprocess.run(
                    ["systemctl", "--user", "show", "--property=ActiveState", "--value",
                     f"unixnupad-device-lease-{request_id}.service"],
                    capture_output=True, text=True, check=True, timeout=5,
                )
                if result.stdout.strip() in {"inactive", "failed"}:
                    continue
            raise RuntimeError(f"this chat already has device request {request_id} ({phase})")
        if busy:
            raise RuntimeError("this chat already has a device request")
        yield


def submit(root, args):
    thread = current_thread()
    with submission_slot(root, thread):
        reject_low_battery(root)
        start_request(root, args, thread)


def start_request(root, args, thread):
    if not LOCK.is_file():
        raise RuntimeError(f"shared lock does not exist: {LOCK}")
    arguments = args.runner_args
    if arguments and arguments[0] == "--":
        arguments = arguments[1:]
    if not arguments or args.wait_seconds <= 0 or args.claim_seconds <= 0:
        raise RuntimeError("provide runner arguments and positive timeouts")
    node = shutil.which("node")
    if not node:
        raise RuntimeError("node was not found on PATH")
    codex_home = Path(os.environ.get("CODEX_HOME") or Path.home() / ".codex")
    socket = (codex_home / "app-server-control/app-server-control.sock").absolute()
    if not socket.is_socket():
        raise RuntimeError(f"Codex App Server socket is unavailable: {socket}")

    directory = root / str(uuid4())
    directory.mkdir(mode=0o700, parents=True)
    claim = shlex.join([sys.executable, str(Path(__file__).resolve()), "claim", directory.name])
    request = {
        "thread": thread,
        "argv": [sys.executable, "-u", str(SCRIPTS / RUNNERS[args.runner]), *arguments],
        "node": node,
        "socket": str(socket),
        "claim_command": claim,
        "wait_until": time.monotonic() + args.wait_seconds,
        "claim_seconds": args.claim_seconds,
    }
    (directory / "request.json").write_text(json.dumps(request) + "\n")
    set_status(directory, "pausing")
    environment = [f"--setenv=PATH={os.environ['PATH']}"]
    if os.environ.get("CODEX_HOME"):
        environment.append(f"--setenv=CODEX_HOME={os.environ['CODEX_HOME']}")
    unit = f"unixnupad-device-lease-{directory.name}"
    try:
        subprocess.run(
            ["systemd-run", "--user", "--quiet", "--collect", "--property=Type=exec",
             f"--unit={unit}", f"--working-directory={Path.cwd()}", *environment, "--",
             sys.executable, str(Path(__file__).resolve()), "_worker", str(directory)],
            check=True,
        )
    except (OSError, subprocess.CalledProcessError) as error:
        set_status(directory, "failed", error=str(error))
        raise
    print(f"Queued {directory.name}. Status and runner log: {directory}")
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        status = read_json(directory / "status.json")
        if status["phase"] in {"failed", "cancelled"}:
            raise RuntimeError(status.get("error") or status.get("reason") or status["phase"])
        if status["phase"] != "pausing":
            print("End this Codex turn now. The service will wake this chat after acquiring the lease.")
            return
        time.sleep(0.1)
    raise RuntimeError(f"device request did not confirm its pause. Check status for {directory.name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    request = actions.add_parser("request", help="queue a runner and return immediately")
    request.add_argument("--wait-seconds", type=int, default=3600)
    request.add_argument("--claim-seconds", type=int, default=180)
    request.add_argument("runner", choices=RUNNERS)
    request.add_argument("runner_args", nargs=argparse.REMAINDER)
    for action in ("claim", "status", "cancel"):
        actions.add_parser(action).add_argument("request_id", type=uuid_argument)
    actions.add_parser("_worker").add_argument("directory", type=Path)
    actions.add_parser("_battery-monitor")
    args = parser.parse_args()
    try:
        if args.action == "_worker":
            worker(args.directory)
            return
        runtime = os.environ.get("XDG_RUNTIME_DIR")
        if not runtime:
            raise RuntimeError("XDG_RUNTIME_DIR is missing from this user session")
        root = Path(runtime) / "unixnupad-device-lease"
        if args.action == "_battery-monitor":
            monitor(root, LOCK)
            return
        if args.action == "request":
            submit(root, args)
            return
        directory = root / args.request_id
        if args.action == "status":
            print((directory / "status.json").read_text(), end="")
        elif args.action == "cancel":
            decide(directory, "cancel", {"pausing", "waiting", "offered"})
        else:
            if current_thread() != read_json(directory / "request.json")["thread"]:
                raise RuntimeError("the grant belongs to another Codex chat")
            decide(directory, "claim", {"offered"})
            print(f"Claim registered. Status and runner log: {directory}")
    except (argparse.ArgumentTypeError, KeyError, OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
