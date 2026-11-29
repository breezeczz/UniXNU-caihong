#!/usr/bin/env python3
"""Collect read-only Android porting inputs from the bound OPD2404."""

import argparse
from contextlib import nullcontext
from datetime import datetime, timezone
import gzip
import hashlib
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess

from pad_device_identity import LOCK, bound_serial
from pad_device_lease import LOCK_FD_ENV, inherited_lease


PROPERTIES = (
    "ro.product.model", "ro.product.device", "ro.product.manufacturer",
    "ro.soc.model", "ro.soc.manufacturer", "ro.board.platform",
    "ro.build.fingerprint", "ro.build.version.release", "ro.build.version.sdk",
    "ro.vendor.build.fingerprint", "ro.boot.hardware", "ro.boot.bootloader",
    "ro.boot.verifiedbootstate", "ro.boot.flash.locked", "ro.boot.slot_suffix",
    "ro.boot.ddrinfo", "ro.boot.prjname", "ro.boot.project_name",
)

QUERIES = {
    "kernel": ["shell", "uname", "-a"],
    "page-size": ["shell", "getconf", "PAGE_SIZE"],
    "cpuinfo": ["shell", "cat", "/proc/cpuinfo"],
    "meminfo": ["shell", "cat", "/proc/meminfo"],
    "iomem": ["shell", "cat", "/proc/iomem"],
    "interrupts": ["shell", "cat", "/proc/interrupts"],
    "partitions": ["shell", "cat", "/proc/partitions"],
    "partition-links": ["shell", "ls", "-l", "/dev/block/by-name"],
    "android-features": ["shell", "pm", "list", "features"],
    "audio-cards": ["shell", "cat", "/proc/asound/cards"],
    "audio-pcm": ["shell", "cat", "/proc/asound/pcm"],
    "input-devices": ["shell", "cat", "/proc/bus/input/devices"],
    "display-size": ["shell", "wm", "size"],
    "display-density": ["shell", "wm", "density"],
    "framebuffer-size": ["shell", "cat", "/sys/class/graphics/fb0/virtual_size"],
    "framebuffer-stride": ["shell", "cat", "/sys/class/graphics/fb0/stride"],
    "framebuffer-bpp": ["shell", "cat", "/sys/class/graphics/fb0/bits_per_pixel"],
    "cmdline": ["shell", "cat", "/proc/cmdline"],
    "bootconfig": ["shell", "cat", "/proc/bootconfig"],
    "kernel-config": ["exec-out", "cat", "/proc/config.gz"],
    "fdt": ["exec-out", "cat", "/sys/firmware/fdt"],
}
for _cpu in range(8):
    for _reg in ("id_aa64mmfr0_el1", "id_aa64isar1_el1", "id_aa64isar2_el1"):
        QUERIES[f"cpu{_cpu}-{_reg}"] = [
            "shell", "cat", f"/sys/devices/system/cpu/cpu{_cpu}/regs/identification/{_reg}",
        ]

ROOT_READS = {
    "root-fdt": "/sys/firmware/fdt",
    "root-iomem": "/proc/iomem",
    "root-partitions": "/proc/partitions",
    "root-input-devices": "/proc/bus/input/devices",
    "root-cmdline": "/proc/cmdline",
    "root-bootconfig": "/proc/bootconfig",
    "userdata-start": "/sys/class/block/sda14/start",
    "userdata-size": "/sys/class/block/sda14/size",
    "ufs-logical-block-size": "/sys/class/block/sda/queue/logical_block_size",
}


def root_queries():
    """Fixed, reviewed reads; the flag never accepts arbitrary root commands."""
    # Give adb shell one fully quoted command. The shell v2 protocol also
    # preserves the remote exit status, unlike exec-out on this Android build.
    return {name: ["shell", "-T", shlex.join(["su", "-c", shlex.join(["cat", path])])]
            for name, path in ROOT_READS.items()}


def invoke(serial, arguments, lock, timeout=30):
    """Select the bound tablet and forward a lease when run by the old service."""
    argv = ["adb", "-s", serial, *arguments]
    env = dict(os.environ, ANDROID_SERIAL=serial)
    descriptors = ()
    if lock is not None:
        descriptors = (lock.fileno(),)
        env[LOCK_FD_ENV] = str(lock.fileno())
    return subprocess.run(argv, capture_output=True, timeout=timeout,
                          env=env, pass_fds=descriptors)


def capture_problem(name, data, output):
    """ADB exec-out and pull can return zero even when the artifact is absent."""
    if name in ("fdt", "root-fdt"):
        if len(data) < 40 or data[:4] != b"\xd0\x0d\xfe\xed":
            return "no flattened device tree returned"
        total = struct.unpack_from(">I", data, 4)[0]
        if total < 40 or total > len(data):
            return "truncated flattened device tree"
    elif name == "kernel-config":
        try:
            config = gzip.decompress(data)
        except (OSError, EOFError):
            return "no valid compressed kernel configuration returned"
        if b"CONFIG_ARM64_" not in config:
            return "kernel configuration lacks ARM64 settings"
    elif name == "device-tree":
        if not any(path.is_file() for path in (output / "device-tree").rglob("*")):
            return "no device-tree property files pulled"
    elif name in ("page-size", "userdata-start", "userdata-size", "ufs-logical-block-size"):
        if not data.strip().isdigit() or int(data.strip()) <= 0:
            return "no positive numeric value returned"
    elif name == "android-features" and not any(line.startswith(b"feature:") for line in data.splitlines()):
        return "no Android framework features returned"
    elif not data.strip():
        return "empty output"
    elif b"permission denied" in data.lower() or b"inaccessible or not found" in data.lower():
        return "device reported an inaccessible input"
    return None


def survey(output, lock, root_read_only=False):
    serial = bound_serial("adb")
    # Check the actual target before reading board inputs; never discover a replacement.
    properties = {}
    for key in PROPERTIES:
        result = invoke(serial, ["shell", "getprop", key], lock)
        if result.returncode:
            raise RuntimeError(f"cannot read {key} from the bound tablet")
        properties[key] = result.stdout.decode(errors="replace").strip()
    if (properties["ro.product.model"], properties["ro.soc.model"]) != ("OPD2404", "SM8650"):
        raise RuntimeError("bound device is not the expected OPD2404 / SM8650 tablet")

    output.mkdir(parents=True, exist_ok=False)
    records = []
    manifest = {
        "observed_at": datetime.now(timezone.utc).isoformat(),
        "device_key": "unixnupad", "adb_serial": serial,
        "access": "direct" if lock is None else "inherited-lease",
        "read_only": True, "root_read_only": root_read_only,
        "properties": properties, "queries": records,
        "limitations": [
            "No device writes, reboot, firmware changes or flashing.",
            "Root is used only for the fixed read list when explicitly requested with --root-read-only.",
            "Permission errors remain evidence of missing inputs.",
            "Android page size is not proof of every granule supported by the CPU.",
            "Linux-exposed ID registers do not establish XNU EL1 access or PAC execution.",
        ],
    }
    manifest_path = output / "survey.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")
    queries = dict(QUERIES)
    queries["device-tree"] = ["pull", "/sys/firmware/devicetree/base", str(output / "device-tree")]
    if root_read_only:
        queries.update(root_queries())
    for name, arguments in queries.items():
        record = {"name": name, "argv": ["adb", "-s", serial, *arguments]}
        try:
            result = invoke(serial, arguments, lock, timeout=120 if name == "device-tree" else 30)
            stdout = output / f"{name}.stdout"
            stderr = output / f"{name}.stderr"
            stdout.write_bytes(result.stdout)
            stderr.write_bytes(result.stderr)
            record.update(exit_code=result.returncode, stdout=stdout.name, stderr=stderr.name,
                          sha256=hashlib.sha256(result.stdout).hexdigest())
            problem = capture_problem(name, result.stdout, output)
            if result.returncode or problem:
                record.update(result="unavailable", reason=problem or "ADB command failed")
            else:
                record["result"] = "captured"
        except subprocess.TimeoutExpired:
            record.update(error="timeout")
        records.append(record)
        manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")
        print(f"{name}: {record.get('error', record.get('exit_code'))}", flush=True)
    print(f"Saved board inputs: {manifest_path}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--direct", action="store_true", help="access the bound tablet directly over ADB")
    parser.add_argument("--root-read-only", action="store_true",
                        help="use su only for the fixed board-input reads; requires user authorization")
    args = parser.parse_args()
    try:
        direct = args.direct and LOCK_FD_ENV not in os.environ
        with (nullcontext() if direct else inherited_lease(LOCK)) as lock:
            survey(args.output.resolve(), lock, args.root_read_only)
    except (KeyError, OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
