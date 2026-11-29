#!/usr/bin/env python3
"""Build the documented root-window image on the host; never flash a device."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sources/UniXNU/scripts"))
from unixnu import cli, userdata
from unixnu.config import Context


args = cli.parser().parse_args(["userdata", "-D", str(ROOT), "--os", "macos-27"])
ctx = Context(args)
base = ctx.work
storage = base / "storage"
storage.mkdir(exist_ok=True)
args.object = [f"{name}.vroot={base / 'tree/build' / ('verified-root-' + name) / 'hashes.bin'}"
               for name in ("OS", "SystemOS", "App")]
with tempfile.TemporaryDirectory(dir=storage, prefix=".userdata-build-") as directory:
    ctx.work = Path(directory)
    image = userdata.build(ctx)
    report = image.with_suffix(".json")
    result = json.loads(report.read_text())
    for item in result["windows"]:
        if item["sha256"] != ctx.board["root"][item["name"].lower() + "_image_sha256"]:
            raise SystemExit("Written raw root differs from the profile's original image")
    destination = storage / "userdata"
    destination.mkdir(exist_ok=True)
    target = destination / image.name
    # A generic unbound flash command is not an executable installation plan.
    result.pop("flash_command", None)
    result.update(image=str(target.relative_to(ROOT)), device="OPD2404", adb_serial="e04f9d16",
                  installation_authorized=False, device_writes_performed=False,
                  fastboot_serial_verified=False, android_userdata_preserved_so_far=True,
                  installation_effect="Writing this image to userdata would replace Android userdata.")
    image.replace(target)
    (destination / report.name).write_text(json.dumps(result, indent=2) + "\n")
    (ROOT / "evidence/userdata-image-build.json").write_text(json.dumps(result, indent=2) + "\n")
print("Prepared the host root-window image; no installation or physical access performed.")
