"""Host battery policy for the shared unixnuPad device lock."""

from concurrent.futures import ThreadPoolExecutor
import fcntl
import json
import os
from pathlib import Path
import re
import subprocess
import time
from uuid import uuid4

from pad_device_identity import bound_serial, load_identity

MINIMUM = 15
RECOVERY = 80
CONTROL_SCRIPT = Path(__file__).with_name("pad_codex_lease.cjs")
PENDING = {"pausing", "waiting", "offered"}


def codex_control(request, action, **params):
    message = {"socket": request["socket"], "threadId": request["thread"], "action": action, **params}
    result = subprocess.run(
        [request["node"], str(CONTROL_SCRIPT)],
        input=json.dumps(message), capture_output=True, text=True, timeout=10,
    )
    if result.returncode:
        raise RuntimeError(f"Codex {action} failed: {result.stderr.strip()}")
    try:
        return json.loads(result.stdout)
    except ValueError as error:
        raise RuntimeError(f"Codex {action} returned no valid response") from error


def battery_level(output):
    levels = re.findall(r"^\s*level:\s*(\d+)\s*$", output, re.MULTILINE)
    scales = re.findall(r"^\s*scale:\s*(\d+)\s*$", output, re.MULTILINE)
    if len(levels) == 1 and scales == ["100"] and int(levels[0]) <= 100:
        return int(levels[0])
    return None


def sample_android_battery():
    """Read only the bound tablet; discovery has no battery target yet."""
    if not load_identity().get("adb_serial"):
        return None
    serial = bound_serial("adb")
    try:
        result = subprocess.run(
            ["adb", "-s", serial, "shell", "dumpsys", "battery"],
            capture_output=True, text=True, timeout=5,
        )
    except (OSError, subprocess.TimeoutExpired):
        return None
    return battery_level(result.stdout) if result.returncode == 0 else None


def write_json(path, value):
    temporary = path.with_name(f".{path.name}.{uuid4()}")
    try:
        temporary.write_text(json.dumps(value) + "\n")
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)


def record_decision(directory, choice):
    temporary = directory / str(uuid4())
    try:
        temporary.write_text(choice + "\n")
        os.link(temporary, directory / "decision")
    finally:
        temporary.unlink(missing_ok=True)


def battery_state(root):
    try:
        state = json.loads((root / "battery.json").read_text())
    except FileNotFoundError:
        return {"blocked": False}
    # Records created before the recovery threshold only have a percentage.
    state.setdefault("blocked", state["percent"] < MINIMUM)
    return state


def battery_block_reason(state):
    return (f"unixnuPad battery protection active ({state['percent']}%). "
            f"Charge to at least {RECOVERY}% in Android before submitting again")


def reject_low_battery(root):
    state = battery_state(root)
    if state["blocked"]:
        raise RuntimeError(battery_block_reason(state))


def pause_and_cancel(root):
    chats = {}
    for path in root.glob("*/request.json"):
        try:
            phase = json.loads(path.with_name("status.json").read_text())["phase"]
            request = json.loads(path.read_text())
            thread = request.get("thread")
            if thread and request.get("socket") and request.get("node"):
                chats[thread] = request
            if phase in PENDING:
                record_decision(path.parent, "cancel")
        except (FileNotFoundError, FileExistsError):
            continue

    def suspend(request):
        try:
            result = codex_control(request, "batteryPause",
                                   goalRecord=str(root / f"{request['thread']}.goal.json"))
            if result.get("paused") or result.get("interrupted"):
                print(f"Low battery paused device chat {request['thread']}", flush=True)
        except (OSError, RuntimeError, subprocess.SubprocessError) as error:
            print(f"Low battery: could not suspend {request['thread']}: {error}", flush=True)

    with ThreadPoolExecutor(max_workers=8) as pool:
        list(pool.map(suspend, chats.values()))


def update_battery(root):
    """Call while holding the shared device lock."""
    previous = battery_state(root)["blocked"]
    level = sample_android_battery()
    if level is None:
        return previous
    blocked = level < (RECOVERY if previous else MINIMUM)
    write_json(root / "battery.json", {
        "percent": level, "observed_at": int(time.time()), "blocked": blocked,
    })
    if blocked != previous:
        print(f"unixnuPad battery {level}% ({'queue suspended' if blocked else 'submissions open'})",
              flush=True)
    return blocked


def blocked_on_battery(directory):
    state = battery_state(directory.parent)
    if not state["blocked"]:
        return False
    write_json(directory / "status.json", {"phase": "cancelled", "reason": battery_block_reason(state)})
    return True


def battery_cancelled(directory):
    return check_battery(directory.parent) and blocked_on_battery(directory)


def check_battery(root):
    if not update_battery(root):
        return False
    pause_and_cancel(root)
    return True


def monitor(root, lock_path):
    root.mkdir(mode=0o700, parents=True, exist_ok=True)
    with lock_path.open("r+") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return
        check_battery(root)
