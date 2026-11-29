#!/usr/bin/env python3
"""Compose the captured stock DTB/DTBO selected by this tablet's bootloader."""
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile


ROOT = Path(os.environ.get("UNIXNU_DEVICE", Path(__file__).resolve().parents[1])).resolve()


def digest(data):
    return hashlib.sha256(data).hexdigest()


def root_properties(data):
    magic, size, off_struct, off_strings = struct.unpack_from(">4I", data)
    if magic != 0xD00DFEED or size != len(data):
        raise ValueError("Invalid FDT header/size")
    values, depth, at = {}, -1, off_struct
    while at + 4 <= size:
        token, = struct.unpack_from(">I", data, at)
        at += 4
        if token == 1:
            depth += 1
            at = (data.index(b"\0", at) + 4) & ~3
        elif token == 2:
            depth -= 1
        elif token == 3:
            length, nameoff = struct.unpack_from(">II", data, at)
            at += 8
            end = data.index(b"\0", off_strings + nameoff)
            name = data[off_strings + nameoff:end].decode()
            if at + length > size:
                raise ValueError("FDT property outside image")
            if depth == 0:
                values[name] = data[at:at + length]
            at = (at + length + 3) & ~3
        elif token == 4:
            continue
        elif token == 9:
            return values
        else:
            raise ValueError("Unknown FDT token")
    raise ValueError("Missing FDT end token")


def main():
    capture = json.loads((ROOT / "evidence/stock-boot-inputs.json").read_text())
    cache = ROOT / ".cache/firmware"
    vendor = (cache / "stock-vendor-dtbs.bin").read_bytes()
    dtbo = (cache / "stock-dtbo.img").read_bytes()
    if digest(vendor) != capture["vendor_boot"]["dtb_sha256"] or digest(dtbo) != capture["dtbo"]["sha256"]:
        raise SystemExit("Captured stock DTB/DTBO inputs differ from the recorded hashes")
    bases, at = [], 0
    while at < len(vendor):
        magic, length = struct.unpack_from(">II", vendor, at)
        if magic != 0xD00DFEED or length < 40 or at + length > len(vendor):
            raise SystemExit("Invalid concatenated stock FDT")
        bases.append(vendor[at:at + length])
        at += length
    magic, total, header, entry_size, count, entries, _page, version = struct.unpack_from(">8I", dtbo)
    if magic != 0xD7B7AB1E or version != 0 or entry_size < 32 or header < 32 or total > len(dtbo):
        raise SystemExit("Unrecognized Android DTBO table")
    base_index = int(capture["properties"]["ro.boot.dtb_idx"])
    overlay_index = int(capture["properties"]["ro.boot.dtbo_idx"])
    if not (base_index < len(bases) and overlay_index < count and entries + count * entry_size <= total):
        raise SystemExit("Bootloader selection lies outside the captured stock table")
    length, offset = struct.unpack_from(">II", dtbo, entries + overlay_index * entry_size)
    if offset + length > total:
        raise SystemExit("Selected overlay lies outside its table")
    base, overlay = bases[base_index], dtbo[offset:offset + length]
    metadata = root_properties(overlay)
    output = cache / "caihong.dtb"
    with tempfile.TemporaryDirectory(dir=cache, prefix=".dtb-") as directory:
        work = Path(directory)
        (work / "base.dtb").write_bytes(base)
        (work / "overlay.dtbo").write_bytes(overlay)
        candidate = work / "composed.dtb"
        subprocess.run(["fdtoverlay", "-i", work / "base.dtb", "-o", candidate, work / "overlay.dtbo"], check=True)
        # libfdt overlays merge fragments, but Qualcomm's board selector metadata
        # is stored on the DTBO root. Preserve its exact bytes as well.
        for name, value in metadata.items():
            subprocess.run(["fdtput", "-t", "bx", candidate, "/", name,
                            *[f"{byte:02x}" for byte in value]], check=True)
        composed = candidate.read_bytes()
        actual = root_properties(composed)
        if any(actual.get(name) != value for name, value in metadata.items()):
            raise SystemExit("Composed selector metadata differs from the original DTBO")
        live = root_properties((ROOT / "out/root-diagnosis/stock-fdt.bin").read_bytes())
        identities = {}
        for name in ("compatible", "qcom,msm-id", "qcom,board-id", "qcom,pmic-id"):
            identities[name] = dict(composed=actual.get(name, b"").hex(), live=live.get(name, b"").hex())
            if identities[name]["composed"] != identities[name]["live"]:
                raise SystemExit(f"Selected stock tree identity differs from this tablet: {name}")
        candidate.replace(output)
    record = dict(source_vendor_sha256=digest(vendor), source_dtbo_sha256=digest(dtbo),
                  base_records=len(bases), selected_dtb_index=base_index, selected_dtbo_index=overlay_index,
                  base_sha256=digest(base), overlay_sha256=digest(overlay), composed_sha256=digest(composed),
                  identity_comparison=identities, output=str(output.relative_to(ROOT)),
                  hardware_boot_verified=False,
                  root_metadata="Exact original root property bytes from the selected Qualcomm DTBO.")
    (ROOT / "evidence/firmware-dtb.json").write_text(json.dumps(record, indent=2) + "\n")
    print(f"Composed {output}: {len(composed)} bytes, sha256 {digest(composed)}")


if __name__ == "__main__":
    main()
