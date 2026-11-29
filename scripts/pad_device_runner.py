#!/usr/bin/env python3
"""Identify or access the tablet through an inherited device-service lease."""

import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import subprocess
import sys

from pad_device_identity import CONFIG, LOCK, bound_serial, load_identity, validate_serial
from pad_device_lease import LOCK_FD_ENV, inherited_lease


def run(argv, lock, timeout=15):
    """Keep the service's descriptor in every device-access child process."""
    return subprocess.run(argv, capture_output=True, text=True, timeout=timeout,
                          pass_fds=(lock.fileno(),))


def inventory(transport, lock):
    command = [transport, "devices", "-l"]
    result = run(command, lock)
    if result.returncode:
        raise RuntimeError(f"{transport} enumeration failed: {result.stderr.strip()}")
    devices = []
    for line in result.stdout.splitlines():
        fields = line.split()
        if len(fields) < 2 or line.startswith("List of devices"):
            continue
        if transport == "adb" and not any(f.startswith("usb:") for f in fields[2:]):
            continue
        devices.append({"serial": fields[0], "state": fields[1], "description": line})
    return devices


def select_device(devices, identity):
    candidates = {}
    for transport, records in devices.items():
        for record in records:
            try:
                serial = validate_serial(record["serial"], identity)
            except RuntimeError:
                continue
            candidates.setdefault(serial, {})[transport] = record
    configured = identity.get("adb_serial") or identity.get("fastboot_serial")
    if configured:
        validate_serial(configured, identity)
        if configured not in candidates:
            raise RuntimeError("the bound tablet is not connected; refusing to select another device")
        return configured, candidates[configured]
    if len(candidates) != 1:
        raise RuntimeError(f"expected one non-xigua USB device, found {sorted(candidates)}")
    return next(iter(candidates.items()))


def checked(argv, lock):
    result = run(argv, lock)
    if result.returncode:
        raise RuntimeError(f"device query failed: {result.stderr.strip()}")
    return result.stdout.strip()


def identify(output, lock):
    identity = load_identity()
    devices = {transport: inventory(transport, lock) for transport in ("adb", "fastboot")}
    serial, transports = select_device(devices, identity)
    evidence = {"observed_at": datetime.now(timezone.utc).isoformat(),
                "device_key": "unixnupad", "serial": serial, "transports": transports}
    if "adb" in transports:
        if transports["adb"]["state"] != "device":
            raise RuntimeError(f"tablet ADB is {transports['adb']['state']}; authorize it before binding")
        properties = checked(["adb", "-s", serial, "shell", "getprop"], lock)
        wanted = {"ro.product.model", "ro.product.device", "ro.product.manufacturer",
                  "ro.soc.model", "ro.boot.serialno"}
        evidence["android_properties"] = {}
        for line in properties.splitlines():
            if line.startswith("[") and "]: [" in line and line.endswith("]"):
                key, value = line[1:-1].split("]: [", 1)
                if key in wanted:
                    evidence["android_properties"][key] = value
        evidence["battery"] = checked(["adb", "-s", serial, "shell", "dumpsys", "battery"], lock)
        identity["adb_serial"] = serial
        identity["label"] = evidence["android_properties"].get("ro.product.model", identity["label"])
    if "fastboot" in transports:
        identity["fastboot_serial"] = serial
    # Never infer the other transport's serial before observing it in that mode.
    output.mkdir(parents=True, exist_ok=False)
    (output / "identity.json").write_text(json.dumps(evidence, indent=2) + "\n")
    temporary = CONFIG.with_suffix(".json.tmp")
    temporary.write_text(json.dumps(identity, indent=2) + "\n")
    temporary.replace(CONFIG)
    print(json.dumps({"identity": identity, "evidence": str(output / "identity.json")}, indent=2))


def device_argv(transport, arguments):
    if not arguments or arguments[0].startswith("-"):
        raise RuntimeError("provide a device command, without global transport options")
    forbidden = {"-s", "--serial", "-t", "--transport-id", "-d", "-e", "-H", "-P", "-L", "--"}
    # Arguments following an ADB shell command belong to the device's shell.
    options = arguments[:1] if transport == "adb" and arguments[0] == "shell" else arguments
    if any(arg in forbidden or arg.startswith(("--serial=", "--transport-id=", "-s", "-t", "-H", "-P", "-L"))
           for arg in options):
        raise RuntimeError("device selection is fixed by device.json")
    if arguments[0] in {"devices", "connect", "disconnect", "kill-server", "start-server", "reconnect"}:
        raise RuntimeError("this runner accepts commands for the bound device only")
    return [transport, "-s", bound_serial(transport), *arguments]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("identify").add_argument("--output", type=Path, required=True)
    for action in ("adb", "fastboot"):
        command = actions.add_parser(action)
        command.add_argument("--timeout", type=int, default=120)
        command.add_argument("arguments", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    try:
        with inherited_lease(LOCK) as lock:
            if args.action == "identify":
                identify(args.output.resolve(), lock)
            else:
                arguments = args.arguments[1:] if args.arguments[:1] == ["--"] else args.arguments
                argv = device_argv(args.action, arguments)
                env = dict(os.environ, ANDROID_SERIAL=argv[2], **{LOCK_FD_ENV: str(lock.fileno())})
                result = subprocess.run(argv, env=env, pass_fds=(lock.fileno(),), timeout=args.timeout)
                raise SystemExit(result.returncode)
    except (KeyError, OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
