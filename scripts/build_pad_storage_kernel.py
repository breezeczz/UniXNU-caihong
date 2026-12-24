#!/usr/bin/env python3
"""Build the audited storage kernel separately from the preserved entry image."""
import argparse
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sources/UniXNU/scripts"))
from unixnu import cli
from unixnu.config import Context, parse_config


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--direct-ufs", action="store_true", help="Bind Data to the separate OPD2404 UFS partition")
    parser.add_argument("--edge-scheduler", action="store_true", help="Build the OPD2404 E/P scheduler candidate in a separate tree")
    parser.add_argument("--gop-display", action="store_true", help="Enable the project's native GOP display backend")
    parser.add_argument("--dpu-commit-active", action="store_true", help="Queue the next direct swap after the active DPU flush")
    parser.add_argument("--backlight-pm", action=argparse.BooleanOptionalAction, default=None,
                        help="Switch both OPD2404 LED backlights on native display sleep and wake (default with GOP)")
    parser.add_argument("--dpu-fence-gate", action="store_true", help="Dispatch a completed A750 fence through the framebuffer gate from the GPU worker")
    parser.add_argument("--a750-gmu-dma", action="store_true", help="Include the selected GMU SMMU context objects")
    parser.add_argument("--a750-gmu-firmware", action="store_true", help="Add the bound A750 firmware and shared GMU loader")
    parser.add_argument("--a750-client-vm", action="store_true", help="Include the native A750 per-process GPU VM")
    parser.add_argument("--a750-graphics", action="store_true", help="Include the native A750 macOS accelerator")
    parser.add_argument("--a750-cp-timestamps", action="store_true", help="Measure submitted buffers with the Adreno command processor clock")
    variants = parser.add_mutually_exclusive_group()
    variants.add_argument("--a750-scoped-imports", action="store_true", help="Build the matching sheng GPU driver for scoped host imports")
    variants.add_argument("--a750-batch-retire", action="store_true", help="Acquire imported buffers once for a group of completed jobs in the same GPU VM")
    variants.add_argument("--a750-upstream", type=Path, default=None, help="Build using a synced upstream Adreno740 checkout directory")
    parser.add_argument("--wifi-stack", action="store_true", help="Link the sheng ath12k runtime for the OPD2404 endpoint")
    parser.add_argument("--bluetooth", action="store_true", help="Link the caihong WCN7850 HCI UART and stock firmware")
    parser.add_argument("--iris33", action="store_true", help="Include the SM8650 video firmware transport")
    opts = parser.parse_args()
    if opts.bluetooth and not opts.wifi_stack:
        parser.error("--bluetooth requires --wifi-stack for the shared radio power rails")
    os.environ["UNIXNU_PAD_BLUETOOTH"] = "1" if opts.bluetooth else "0"
    if opts.iris33 and not opts.direct_ufs:
        parser.error("--iris33 loads the tablet firmware from the direct UFS Data addon")
    os.environ["UNIXNU_PAD_IRIS33"] = "1" if opts.iris33 else "0"
    if opts.backlight_pm is None:
        opts.backlight_pm = opts.gop_display
    if (opts.a750_batch_retire or opts.a750_scoped_imports or opts.a750_upstream) and not opts.a750_graphics:
        parser.error("A submission variant requires --a750-graphics")
    if opts.a750_cp_timestamps and not (opts.a750_scoped_imports or opts.a750_upstream):
        parser.error("The A750 timestamp profile uses --a750-scoped-imports or --a750-upstream")
    if opts.gop_display and not opts.direct_ufs:
        parser.error("The OPD2404 GOP handoff is qualified for the direct UFS path")
    if opts.backlight_pm and not opts.gop_display:
        parser.error("--backlight-pm requires --gop-display")
    if opts.dpu_commit_active and not opts.gop_display:
        parser.error("--dpu-commit-active requires --gop-display")
    if opts.dpu_fence_gate and not (opts.gop_display and opts.a750_graphics):
        parser.error("--dpu-fence-gate requires --gop-display and --a750-graphics")
    client_vm = opts.a750_client_vm or opts.a750_graphics
    gmu_firmware = opts.a750_gmu_firmware or client_vm
    gmu_dma = opts.a750_gmu_dma or gmu_firmware
    if gmu_dma and not opts.direct_ufs:
        parser.error("The OPD2404 GMU SMMU context requires the direct UFS path")
    if opts.gop_display:
        gop = json.loads((ROOT / "evidence/direct-ufs-gop-device.json").read_text())
        if not (gop.get("gop_hardware_verified") and gop.get("ready_to_boot_observed") and gop.get("no_ramdisk")):
            raise SystemExit("The direct UFS GOP handoff is unverified")
    args = cli.parser().parse_args(["build", "kernel", "-D", str(ROOT), "--os", "macos-27"])
    ctx = Context(args)
    if opts.bluetooth:
        # macOS matches this stock driver on a paired Classic HID L2CAP
        # control channel. The base profile contains only IOBluetoothFamily.
        hid_driver = "com.apple.driver.IOBluetoothHIDDriver"
        roots = ctx.board["kernel"]["prelink"]["roots"]
        if hid_driver not in roots:
            roots.append(hid_driver)
    # Keep the OS credential and FairPlay providers (including AppleFairplayTextCrypter
    # for FairPlay-encrypted App Store binaries with cryptid=1) plus complete stock USB
    # peripheral class drivers (Audio, Storage/CardReader/SCSI, HID, Networking/Ethernet/CDC,
    # Serial, Billboard, iOS device, Video, optical filesystems) available in the prelinked KC.
    roots = ctx.board["kernel"]["prelink"]["roots"]
    for extra_root in (
        "com.apple.driver.AppleCredentialManager",
        "com.apple.driver.FairPlayIOKit",
        "com.apple.IOTextEncryptionFamily",
        # SMB client filesystem (UniXNU PR #420: smbfs + Compression/triggers deps)
        "com.apple.kec.Compression",
        "com.apple.kext.triggers",
        "com.apple.filesystems.smbfs",
        # USB Audio (DACs, headsets, USB-C audio adapters, capture audio)
        "com.apple.driver.AppleUSBAudio",
        # USB Storage, SD/TF Card Readers, Optical & SCSI passthrough
        "com.apple.driver.AppleUSBCardReader",
        "com.apple.driver.AppleUSBMassStorageInterfaceNub",
        "com.apple.iokit.IOSCSIMultimediaCommandsDevice",
        "com.apple.iokit.IOSCSIReducedBlockCommandsDevice",
        "com.apple.iokit.SCSITaskUserClient",
        "com.apple.filesystems.cd9660",
        "com.apple.filesystems.udf",
        # USB HID Mice, Ambient Light Sensor, Billboard (USB-C docks), iOS devices & helpers
        "com.apple.driver.AppleHIDALSService",
        "com.apple.driver.AppleHIDMouse",
        "com.apple.driver.AppleUSBHIDMouse",
        "com.apple.driver.AppleUSBMergeNub",
        "com.apple.driver.usb.AppleUSBHostBillboardDevice",
        "com.apple.driver.usb.AppleUSBHostDeviceSupport",
        "com.apple.driver.usb.AppleUSBHostiOSDevice",
        # USB Networking / Ethernet (Realtek 8152/8153/8156, ASIX, CDC-ECM/NCM, DriverKit ECM, iPhone tethering)
        "com.apple.driver.usb.networking",
        "com.apple.driver.usb.cdc",
        "com.apple.driver.usb.cdc.ecm",
        "com.apple.driver.usb.cdc.ncm",
        "com.apple.driver.usb.ethernet.asix",
        "com.apple.driver.usb.realtek8153patcher",
        "com.apple.iokit.IOUserEthernet",
        "com.apple.macos.driver.AppleUSBEthernetHost",
        # USB Serial (CDC-ACM, FTDI/CH340/CP210x/PL2303) & Video
        "com.apple.driver.usb.cdc.acm",
        "com.apple.driver.usb.serial",
        "com.apple.iokit.IOVideoFamily",
    ):
        if extra_root not in roots:
            roots.append(extra_root)
    base = ctx.work
    if opts.edge_scheduler:
        if not opts.direct_ufs:
            parser.error("--edge-scheduler requires the OPD2404 direct UFS profile")
        ctx.board["kernel"]["patch_series"].append("device:patches/xnu/edge-series")
    if opts.direct_ufs:
        os.environ["UNIXNU_PAD_DIRECT_UFS"] = "1"
        seed = ROOT / "out/ufs-100g/unixnu-data.apfs"
        seed_record = json.loads(seed.with_suffix(seed.suffix + ".json").read_text())
    else:
        seed = base / "runtime/data-linux-candidate.dbr"
        seed_record = json.loads(seed.with_suffix(seed.suffix + ".json").read_text())
    ctx.work = base / ("storage-ufs" if opts.direct_ufs else "storage")
    if opts.edge_scheduler:
        ctx.work = base / "storage-ufs-edge"
    ctx.tree, ctx.logs = ctx.work / "tree", ctx.work / "logs"
    ctx.config_path = ctx.work / ".config"
    ctx.work.mkdir(parents=True, exist_ok=True)
    adreno = ROOT / "sources/UniXNU/drivers/Adreno740"
    if opts.a750_upstream:
        view = ctx.work / "a750-upstream/Adreno740"
        if view.exists():
            shutil.rmtree(view)
        shutil.copytree(opts.a750_upstream, view, ignore=shutil.ignore_patterns(".git", "build", "out", "tests"))
        adreno = view
    elif opts.a750_scoped_imports:
        from build_pad_scoped_imports import prepare_scoped_adreno
        adreno = ctx.work / "a750-sheng-scoped/Adreno740"
        prepare_scoped_adreno(adreno)
    elif opts.a750_batch_retire:
        view = ctx.work / "a750-batch-retire/Adreno740"
        shutil.copytree(adreno, view, dirs_exist_ok=True, ignore=shutil.ignore_patterns(".git", "build", "out", "tests"))
        subprocess.run(["git", "apply", ROOT / "patches/adreno740/sheng-batch-retired-vm.patch"], cwd=view, check=True)
        adreno = view
    os.environ["UNIXNU_PAD_ADRENO_SOURCE"] = str(adreno)
    os.environ["UNIXNU_PAD_DPU_COMMIT_ACTIVE"] = "1" if opts.dpu_commit_active else "0"
    os.environ["UNIXNU_PAD_BACKLIGHT_PM"] = "1" if opts.backlight_pm else "0"
    os.environ["UNIXNU_PAD_DPU_FENCE_GATE"] = "1" if opts.dpu_fence_gate else "0"
    has_scoped_obs = opts.a750_scoped_imports or (
        opts.a750_upstream is not None
        and "opd2404_scoped_maintenance" in (adreno / "NativeAdrenoVm.cpp").read_text()
    )
    os.environ["UNIXNU_PAD_SCOPED_IMPORTS"] = "1" if has_scoped_obs else "0"
    os.environ["UNIXNU_PAD_A750_CP_TIMESTAMPS"] = "1" if opts.a750_cp_timestamps else "0"
    os.environ["UNIXNU_PAD_A750_BATCH_RETIRE"] = "1" if opts.a750_batch_retire else "0"
    text = (base / ".config").read_text()
    config = parse_config(text)
    # Preserve all of the board's native-16K and compiler ABI selections.
    text += "\n" + (ROOT / "configs/opd2404_storage_macos.config").read_text()
    if opts.gop_display:
        text += "\nCONFIG_XNU_NATIVE_LEGACY_DISPLAY=y\n"
    extra_flags = config["XNU_EXTRA_CFLAGS"] + " -DXNU_SOURCE_STORAGE=1"
    if opts.direct_ufs:
        extra_flags += " -DXNU_PAD_DIRECT_UFS=1"
        archives = ctx.board["kernel"]["archives"]
        archives[archives.index("component:ArmCpu")] = "build_pad_armcpu.py"
        ctx.board["kernel"]["embedded_components"]["ArmCpu"] = "build_pad_armcpu.py"
        ctx.board["components"]["include"].append("QcomGeniSpi")
        ctx.board["kernel"]["embedded_components"]["QcomGeniSpi"] = "build_pad_source_storage.py"
    text += "\nCONFIG_XNU_EXTRA_CFLAGS=" + json.dumps(extra_flags) + "\n"
    extra_archives = config["XNU_EXTRA_LD_ARCHIVES"] + " -Wl,-force_load,{tree}/build/sheng-source-storage/libShengSourceStorage.a"
    if opts.direct_ufs:
        extra_archives += " -Wl,-force_load,{tree}/build/opd2404-watchdog/libPadWatchdog.a"
    os.environ["UNIXNU_PAD_A750_GMU_DMA"] = "1" if gmu_dma else "0"
    os.environ["UNIXNU_PAD_A750_GMU_FIRMWARE"] = "1" if gmu_firmware else "0"
    os.environ["UNIXNU_PAD_A750_CLIENT_VM"] = "1" if client_vm else "0"
    os.environ["UNIXNU_PAD_A750_GRAPHICS"] = "1" if opts.a750_graphics else "0"
    if opts.wifi_stack and not (opts.direct_ufs and opts.gop_display):
        parser.error("--wifi-stack requires direct UFS and the macOS display/network composition")
    os.environ["UNIXNU_PAD_WIFI_STACK"] = "1" if opts.wifi_stack else "0"
    if gmu_dma:
        archives = ctx.board["kernel"]["archives"]
        archives.insert(archives.index("build_pad_source_storage.py"), "build_pad_a750_dma.py")
        extra_archives += " -Wl,-force_load,{tree}/build/opd2404-a750-dma/libPadA750Dma.a"
    if opts.a750_graphics:
        extra_archives += " -Wl,-force_load,{tree}/build/adreno740-accelerator/libAdreno740Accelerator.late.a"
    if not opts.gop_display:
        extra_archives += " -Wl,-force_load,{tree}/build/gop-framebuffer/libGopFramebuffer.late.a"
    text += "CONFIG_XNU_EXTRA_LD_ARCHIVES=" + json.dumps(extra_archives) + "\n"
    text += "CONFIG_XNU_OWNER_DATA_VOLUME_UUID=" + json.dumps(seed_record["volume_uuid"]) + "\n"
    ctx.config_path.write_text(text)
    ctx.config = parse_config(text)
    build = ctx.tree / "build"
    build.mkdir(parents=True, exist_ok=True)
    ipsw_build = ctx.board["ipsw"]["build"]
    for name in ("verified-root-OS", "verified-root-SystemOS", "verified-root-App", f"verified-root-{ipsw_build}"):
        link, source = build / name, base / "tree/build" / name
        if link.is_symlink() and link.resolve() == source.resolve():
            continue
        if link.is_symlink():
            link.unlink()
        elif link.exists():
            raise SystemExit(f"Unexpected existing root-policy path: {link}")
        link.symlink_to(source, target_is_directory=True)
    host = build / "verified-root-host"
    host.mkdir(exist_ok=True)
    library = host / "verified-root.dylib"
    original = base / "tree/build/verified-root-host/verified-root.dylib"
    if not library.exists():
        library.symlink_to(original)
    cache = ctx.tree / ".cache/fakeroot"
    if not cache.exists():
        shutil.copytree(base / "tree/.cache/fakeroot", cache, symlinks=True)
    if not opts.direct_ufs:
        args.data_ramdisk = str(seed)
    elif sys.platform == 'linux':
        toolchain = Path(os.environ.get('UNIXNU_TOOLCHAIN', '/opt/unixnu-linux'))
        generator = toolchain.resolve() / 'XcodeDefault.xctoolchain/usr/bin/iig'
        adapter = ROOT / 'scripts/pad_kernel_iig.py'
        os.environ['IIG'] = shlex.join([sys.executable, str(adapter), str(generator)])
        os.environ['UNIXNU_PAD_IIG_COMPAT'] = str(adapter)
    # Native compilation and strict prelink only. No physical boot or install.
    cli.cmd_build(ctx)
    linked = json.loads((ctx.work / "kernel/kernel.json").read_text())
    report = dict(mode="direct-ufs" if opts.direct_ufs else "audited-source-storage", selected_page_size=16384,
                  cpu_startup_completion="armcpu-edge=1" in ctx.board["payload"]["kernel_args"],
                  wcn7850_stack_linked=opts.wifi_stack, bluetooth_linked=opts.bluetooth,
                  iris33_linked=opts.iris33,
                  root_policy_bundle="evidence/root-policy-build.json",
                  data_seed=str(seed.relative_to(ROOT)),
                  data_volume_uuid=seed_record["volume_uuid"], kernel=str(Path(linked["output"]).relative_to(ROOT)),
                  kernel_sha256=linked["candidate_sha256"], native_sha256=linked["inputs"]["native_sha256"],
                  native_kernel_input_cpu_subtype=linked["statistics"]["native_kernel_input_cpu_subtype"],
                  native_kernel_member_cpu_subtype=linked["statistics"]["native_kernel_member_cpu_subtype"],
                  mapping_complete=linked["mapping_complete"], missing=linked["missing"], stubbed=linked["stubbed"],
                  allow_missing=linked["allow_missing"], runtime_qualified=False, loadable=linked["loadable"],
                  boot_verified=False, gop_display_enabled=opts.gop_display, dpu_commit_active=opts.dpu_commit_active,
                  backlight_pm=opts.backlight_pm, dpu_fence_gate=opts.dpu_fence_gate, a750_gmu_dma_enabled=gmu_dma,
                  a750_gmu_firmware_enabled=gmu_firmware, a750_client_vm_enabled=client_vm,
                  a750_graphics_enabled=opts.a750_graphics, a750_cp_timestamps=opts.a750_cp_timestamps,
                  a750_batch_retire=opts.a750_batch_retire, a750_scoped_imports=opts.a750_scoped_imports, test_suites_run=False)
    if opts.a750_scoped_imports:
        from build_pad_scoped_imports import ADRENO, MAP_RECOVERY, sha
        report["adreno_revision"] = ADRENO
        report["adreno_map_recovery_patch_sha256"] = sha(MAP_RECOVERY)
    elif opts.a750_upstream:
        rev = subprocess.check_output(["git", "-C", str(opts.a750_upstream), "rev-parse", "HEAD"], text=True).strip()
        report["adreno_revision"] = rev
        report["a750_upstream_source"] = str(opts.a750_upstream)
    if opts.bluetooth:
        # Native macOS 26C5035r UART HCI transport (encoding 3) with kernel VSC shim.
        report["bluetooth_transport_encoding"] = 3
        report["bluetooth_transport_from_adt"] = True
        report["bluetooth_stock_address"] = True
        report["bluetooth_hid_driver"] = hid_driver
    name = "direct-ufs-kernel-build.json" if opts.direct_ufs else "storage-kernel-build.json"
    if opts.edge_scheduler:
        report["scheduler_profile"] = "opd2404-edge"
        name = "direct-ufs-edge-kernel-build.json"
    (ROOT / "evidence" / name).write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
