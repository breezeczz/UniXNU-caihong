#!/usr/bin/env python3
"""Build the board's source-storage composition through the existing recipe."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import types


tree = Path(__file__).resolve().parents[1]
device = Path(os.environ["UNIXNU_DEVICE"]).resolve()
os.environ["XNU_SOURCE_STORAGE_TABLES"] = "userdata"
direct_ufs = os.environ.get("UNIXNU_PAD_DIRECT_UFS") == "1"
geni_spi = (tree / "drivers/QcomGeniSpi").resolve()
view = tree / "build/opd2404-storage-device"
(view / "drivers").mkdir(parents=True, exist_ok=True)
ufs_source = tree / "drivers/ShengUfs"
if direct_ufs:
    # The source view is generated per build. Keep the pinned source untouched.
    ufs_source = tree / "build/opd2404-direct-ufs/ShengUfs"
    shutil.copytree(tree / "drivers/ShengUfs", ufs_source, dirs_exist_ok=True, ignore=shutil.ignore_patterns(".git"))
    root_layout = ufs_source / "RootLayout.h"
    layout_source = root_layout.read_text()
    layout_changes = {
        "  uint64_t userdataFirst, userdataLast;   // 4096-byte LBAs on LUN 0":
            "  uint64_t userdataFirst, userdataLast;   // 4096-byte LBAs on LUN 0\n"
            "  uint64_t dataFirst, dataLast, bootFirst, bootLast;",
        '  static const char wanted[] = "userdata";':
            '  static const char wanted[] = "unixnu-root";',
        "    if (match) {\n      if (found) {":
            "    auto nameMatch = [entry](const char *name) {\n"
            "      for (unsigned c = 0; c < 36; ++c) {\n"
            "        if (entry[56 + 2 * c] != static_cast<uint8_t> (name[c]) || entry[57 + 2 * c] != 0) return false;\n"
            "        if (!name[c]) return true;\n"
            "      }\n"
            "      return false;\n"
            "    };\n"
            '    if (nameMatch ("unixnu-data")) {\n'
            '      if (layout->dataFirst) { *why = "duplicate unixnu-data partition"; return false; }\n'
            "      layout->dataFirst = entryFirst;\n"
            "      layout->dataLast = entryLast;\n"
            "    }\n"
            '    if (nameMatch ("unixnu-boot")) {\n'
            '      if (layout->bootFirst) { *why = "duplicate unixnu-boot partition"; return false; }\n'
            "      layout->bootFirst = entryFirst;\n"
            "      layout->bootLast = entryLast;\n"
            "    }\n"
            "    if (match) {\n      if (found) {",
    }
    for old, new in layout_changes.items():
        if layout_source.count(old) != 1:
            raise SystemExit(f"Review the changed UFS RootLayout at {old}")
        layout_source = layout_source.replace(old, new)
    root_layout.write_text(layout_source)
    root_commands = ufs_source / "RootCommands.h"
    commands_source = root_commands.read_text()
    commands_changes = {
        "static IOReturn hostIssue (":
            "static const int kUfsExternalCacheTag = 0;\n"
            "static const void *const kUfsExternalCache = &kUfsExternalCacheTag;\n"
            "static IOReturn hostIssue (",
        "  if (dataBytes) cacheCivac (prds ? buffer : slot.data, dataBytes);":
            "  if (dataBytes && buffer != kUfsExternalCache) cacheCivac (prds ? buffer : slot.data, dataBytes);",
        "  if (dataBytes && direction != 1) cacheInvalidate (buffer ? buffer : slot.data, dataBytes);":
            "  if (dataBytes && direction != 1 && buffer != kUfsExternalCache) cacheInvalidate (buffer ? buffer : slot.data, dataBytes);",
        "status = hostScsiDir (slot, lun, cdb, 10, 2, blocks * 4096U, 1000000, &scsi, prds ? prd : nullptr, prds, prds ? dst : nullptr);":
            "status = hostScsiDir (slot, lun, cdb, 10, 2, blocks * 4096U, 10000000, &scsi, prds ? prd : nullptr, prds, prds ? dst : nullptr);",
        "status = hostScsiDir (slot, 0, cdb, 10, 1, blocks * 4096U, 2000000, &scsi, prds ? prd : nullptr, prds, prds ? src : nullptr);":
            "status = hostScsiDir (slot, 0, cdb, 10, 1, blocks * 4096U, 15000000, &scsi, prds ? prd : nullptr, prds, prds ? src : nullptr);",
    }
    for old, new in commands_changes.items():
        if commands_source.count(old) != 1:
            raise SystemExit(f"Review the changed UFS RootCommands at {old}")
        commands_source = commands_source.replace(old, new)
    root_commands.write_text(commands_source)
    driver = ufs_source / "NativeUfs.cpp"
    driver_source = driver.read_text()
    dpu = driver_source.index("static void dpuEnable (")
    table_start = driver_source.index("  (void) smmu;", dpu)
    table_end = driver_source.index("  dpuClean (l1, bytes);", table_start)
    driver_source = (driver_source[:table_start] + (device / "package/PadDpuTables.inc").read_text()
                     + driver_source[table_end:])
    shutil.copyfile(device / "package/PadA750Dcvs.inc", ufs_source / "PadA750Dcvs.inc")
    shutil.copyfile(device / "package/PadA750JobPhases.inc", ufs_source / "PadA750JobPhases.inc")
    shutil.copyfile(device / "package/PadA750BlockCycles.inc", ufs_source / "PadA750BlockCycles.inc")
    shutil.copyfile(device / "package/PadUfsSmmu.h", ufs_source / "PadUfsSmmu.h")
    shutil.copyfile(device / "package/PadGunyahWatchdog.h", ufs_source / "PadGunyahWatchdog.h")
    shutil.copyfile(device / "sources/UniXNU-sheng/package/QcomRpmh.h", ufs_source / "QcomRpmh.h")
    shutil.copyfile(device / "sources/UniXNU-sheng/package/GpuPowerBoard.h", ufs_source / "GpuPowerBoard.h")
    changes = {
        "constexpr uint32_t kDpuWindow = 0x10000000U, kDpuSlots = 4, kDpuSlotBytes = 32U << 20, kDpuSlotTables = kDpuSlotBytes >> 21;":
            "constexpr uint32_t kDpuWindow = 0x10000000U, kDpuSlots = 8, kDpuSlotBytes = 32U << 20, kDpuSlotTables = kDpuSlotBytes >> 21;",
        "write32 (cb, 0x10, 5U | (7U << 15));": "write32 (cb, 0x10, outputSize | (7U << 15));",
        'PE_parse_boot_argn ("dpu-scanout", &scanout, sizeof (scanout));':
            'PE_get_default("opd2404-dpu-scanout", &scanout, sizeof(scanout));',
        "  if (!gDpuTables || slot >= kDpuSlots || count > kDpuSlotBytes / 4096) return 0;":
            "  if (!gDpuTables || (count && !pages) || slot >= kDpuSlots || count > kDpuSlotBytes / 4096) return 0;\n"
            "  for (unsigned i = 0; i < count; ++i) if (!pages[i] || (pages[i] & 4095) || pages[i] >= (1ull << 36)) return 0;",
        "  const uint64_t attrs = (1ULL << 10) | (1ULL << 6);":
            "  const uint64_t attrs = (3ull << 53) | (1u << 10) | (3u << 6);",
        '#include "SmmuTakeover.h"': '#include "SmmuTakeover.h"\n#include "PadUfsSmmu.h"\n'
            'extern "C" void native_ufs_pad_start_boot_trace(void);',
        "  UfsSmmuPlan plan = planUfsSmmu (stream, dma, bytes, [smmu](unsigned offset) { return read32 (smmu, offset); });":
            "  const auto readSmmu = [smmu](unsigned offset) { return read32 (smmu, offset); };\n"
            "  UfsSmmuPlan plan;\n"
            "  const bool inherited = padInheritUfsSmmu (stream, dma, bytes, readSmmu, plan);\n"
            "  if (!inherited) plan = planUfsSmmu (stream, dma, bytes, readSmmu);",
        "  const char *failure = configureUfsSmmu (plan, stream,":
            "  const char *failure = inherited ? nullptr : configureUfsSmmu (plan, stream,",
        "      hostEnableInterrupt ();":
            "      unsigned polling = 0;\n"
            '      PE_parse_boot_argn ("opd2404-ufs-poll", &polling, sizeof (polling));\n'
            "      if (!polling) hostEnableInterrupt ();",
        "  if (step == UfsWaitStep::Pause) {\n    IODelay (2);":
            "  if (step == UfsWaitStep::Pause) {\n"
            "    if (gHost.ready && canBlock && !hostInterruptMode ()) {\n"
            "      // XNU can turn IODelay into a timer wait. Use a short preemptible\n"
            "      // pause between polls to avoid contending on the timer wait queue.\n"
            "      uint64_t pauseDeadline;\n"
            "      clock_interval_to_deadline (2, kMicrosecondScale, &pauseDeadline);\n"
            "      while (mach_absolute_time () < pauseDeadline) __asm__ volatile (\"yield\");\n"
            "    } else {\n"
            "      IODelay (2);\n"
            "    }",
        "static IOReturn recordTransport (IOReturn result, uint32_t ocs)\n{\n  gRootDiagnostic.result = static_cast<uint32_t> (result);":
            "struct PadUfsPoisonSnap {\n"
            "  uint32_t result, ocs, opcode, protocol, scsi, sense, interrupt, hcs, doorbell, fsr, uic[5];\n"
            "  uint64_t lba, far;\n"
            "};\n"
            "static PadUfsPoisonSnap gPadPoisonSnap = {};\n"
            "static volatile uint32_t gPadPoisonCaptured = 0;\n"
            "static IOReturn recordTransport (IOReturn result, uint32_t ocs)\n"
            "{\n"
            "  if (gHost.poisoned && result != kIOReturnSuccess &&\n"
            "      !__atomic_exchange_n (&gPadPoisonCaptured, 1U, __ATOMIC_ACQ_REL)) {\n"
            "    gPadPoisonSnap.result = static_cast<uint32_t> (result);\n"
            "    gPadPoisonSnap.ocs = ocs;\n"
            "    gPadPoisonSnap.opcode = gRootDiagnostic.opcode;\n"
            "    gPadPoisonSnap.lba = gRootDiagnostic.lba;\n"
            "    gPadPoisonSnap.protocol = gRootDiagnostic.protocol;\n"
            "    gPadPoisonSnap.scsi = gRootDiagnostic.scsi;\n"
            "    gPadPoisonSnap.sense = gRootDiagnostic.sense;\n"
            "    if (gHost.hc) {\n"
            "      gPadPoisonSnap.hcs = read32 (gHost.hc, 0x30);\n"
            "      gPadPoisonSnap.doorbell = read32 (gHost.hc, 0x58);\n"
            "      gPadPoisonSnap.interrupt = read32 (gHost.hc, 0x20);\n"
            "      for (unsigned i = 0; i < 5; ++i) gPadPoisonSnap.uic[i] = read32 (gHost.hc, 0x38 + 4 * i);\n"
            "    }\n"
            "    if (gHost.smmu && gHost.cb) {\n"
            "      gPadPoisonSnap.fsr = read32 (gHost.cb, 0x58);\n"
            "      gPadPoisonSnap.far = uint64_t (read32 (gHost.cb, 0x60)) | (uint64_t (read32 (gHost.cb, 0x64)) << 32);\n"
            "    }\n"
            "    __atomic_store_n (&gPadPoisonCaptured, 2U, __ATOMIC_RELEASE);\n"
            "  }\n"
            "  gRootDiagnostic.result = static_cast<uint32_t> (result);",
        "    __atomic_fetch_add (&native_ufs_block_failures, 1, __ATOMIC_RELAXED);\n    gRootDiagnostic.result = static_cast<uint32_t> (result);":
            "    __atomic_fetch_add (&native_ufs_block_failures, 1, __ATOMIC_RELAXED);\n    if (!gHost.poisoned) gRootDiagnostic.result = static_cast<uint32_t> (result);",
        "  const UfsWaitStep step = ufsWaitStep (gWaitMode, hostInterruptMode (), canBlock, preemptPending, now - started, gSpinTicks);":
            "  const uint64_t effSpinTicks = (__atomic_load_n (&gSlotsBusy, __ATOMIC_RELAXED) >= 6U) ? 0ULL : gSpinTicks;\n"
            "  const UfsWaitStep step = ufsWaitStep (gWaitMode, hostInterruptMode (), canBlock, preemptPending, now - started, effSpinTicks);",
        "  static constexpr unsigned kBounces = 4;":
            "  static constexpr unsigned kBounces = 16;",
        "  online = true;\n  registerService ();":
            "  if (dataPartition) {\n"
            '    setProperty ("IOMaximumByteCountRead", 4ULL * 1024ULL * 1024ULL, 64);\n'
            '    setProperty ("IOMaximumByteCountWrite", 4ULL * 1024ULL * 1024ULL, 64);\n'
            '    setProperty ("IOMaximumBlockCountRead", 1024ULL, 64);\n'
            '    setProperty ("IOMaximumBlockCountWrite", 1024ULL, 64);\n'
            '    setProperty ("IOMaximumSegmentCountRead", 256ULL, 64);\n'
            '    setProperty ("IOMaximumSegmentCountWrite", 256ULL, 64);\n'
            '    setProperty ("IOMaximumSegmentByteCountRead", 256ULL * 1024ULL, 64);\n'
            '    setProperty ("IOMaximumSegmentByteCountWrite", 256ULL * 1024ULL, 64);\n'
            '    setProperty ("IOMinimumSegmentAlignmentByteCount", 4096ULL, 64);\n'
            "  }\n"
            "  online = true;\n  registerService ();",
        "  gRootDiagnostic.cba2r = read32 (smmu, 0x1800 + 4 * bank);":
            "  gRootDiagnostic.cba2r = read32 (smmu, 0x1800 + 4 * bank);\n"
            "  if (inherited && (smr != plan.smr || s2cr != plan.s2cr ||\n"
            "      !padUfsIdentityContext (cbar, gRootDiagnostic.cba2r, sctlr)))\n"
            '    failure = "firmware UFS stream changed during handoff";',
        "  uint64_t absolute = 0;": "  bool dataPartition = false;\n  IOReturn dataIo (IOMemoryDescriptor *, UInt64, UInt64, IOStorageCompletion *);\n  uint64_t absolute = 0;",
        "  bool configure (const char *name, uint64_t absoluteOffset, uint64_t size);":
            "  bool configure (const char *name, uint64_t absoluteOffset, uint64_t size, bool data = false);\n"
            "  bool isDataPartition () const { return dataPartition; }",
        "*value = 512; return kIOReturnSuccess;": "*value = dataPartition ? 4096 : 512; return kIOReturnSuccess;",
        "*value = bytes / 512 - 1;": "*value = bytes / (dataPartition ? 4096 : 512) - 1;",
        'const_cast<char *> ("UFS LUN 0 userdata window, read-only")':
            'const_cast<char *> (dataPartition ? "UFS LUN 0 unixnu-data partition" : "UFS read-only image")',
        "reportWriteProtection (bool *value) override { *value = true;": "reportWriteProtection (bool *value) override { *value = !dataPartition;",
        "doSynchronizeCache () override { return online ? kIOReturnSuccess : kIOReturnNotReady; }":
            "doSynchronizeCache () override { return !online ? kIOReturnNotReady : dataPartition ? hostSyncCache () : kIOReturnSuccess; }",
        "getWriteCacheState (bool *value) override { *value = false; return kIOReturnSuccess; }":
            "getWriteCacheState (bool *value) override { *value = dataPartition; return kIOReturnSuccess; }",
        "bool NativeUfsBlock::configure (const char *name, uint64_t absoluteOffset, uint64_t size)":
            "bool NativeUfsBlock::configure (const char *name, uint64_t absoluteOffset, uint64_t size, bool data)",
        "  strlcpy (label, name, sizeof (label));": "  dataPartition = data;\n  strlcpy (label, name, sizeof (label));",
        "  return configureVerification ();": "  return dataPartition || configureVerification ();",
        "  if (!buffer || !completion || !completion->action || !count || block >= bytes / 512 ||":
            "  if (dataPartition) return dataIo (buffer, block, count, completion);\n  if (!buffer || !completion || !completion->action || !count || block >= bytes / 512 ||",
        "StoreGeometry gStoreGeometry;": "StoreGeometry gStoreGeometry;\nuint64_t gPadDataFirst, gPadDataLast, gPadBootFirst, gPadBootLast;",
        "  gRootObjects = layout->objects;":
            "  gPadDataFirst = layout->dataFirst;\n  gPadDataLast = layout->dataLast;\n"
            "  gPadBootFirst = layout->bootFirst;\n  gPadBootLast = layout->bootLast;\n"
            "  native_ufs_pad_start_boot_trace();\n"
            "  gRootObjects = layout->objects;",
    }
    for old, new in changes.items():
        if driver_source.count(old) != 1:
            raise SystemExit(f"Review the changed UFS block adapter at {old}")
        driver_source = driver_source.replace(old, new)
    additions = [device / "package" / name for name in
                 ("DirectUfsData.inc", "PadA750ClockObserve.inc", "PadA750SmmuObserve.inc",
                  "PadA750GmuClocks.inc", "PadA750GmuDma.inc", "PadA750GmuFirmware.inc",
                  "PadA750GpuDma.inc", "PadA750Scm.inc", "PadA750Cp.inc", "PadA750Zap.inc", "PadA750Bo.inc",
                  "PadA750ClientVm.inc", "PadA750Graphics.inc",
                  "PadA750HfiStartup.inc",
                  "PadA750RpmhObserve.inc", "PadUfsBootTrace.inc")]
    driver.write_text("\n".join([driver_source, *(path.read_text() for path in additions)]))
for link, target in ((view / "package", device / "package"),
                     (view / "drivers/ShengUfs", ufs_source)):
    if link.is_symlink() and link.resolve() == target.resolve():
        continue
    if link.exists() or link.is_symlink():
        raise SystemExit(f"Unexpected storage source view: {link}")
    link.symlink_to(target, target_is_directory=True)

path = tree / "scripts/build-sheng-source-storage.py"
source = path.read_text()
if direct_ufs:
    old = "    flags = ['-DNATIVE_UFS_SOURCE_API=1',"
    wifi_inputs = tree / "build/opd2404-wifi-inputs"
    subprocess.run([sys.executable, device / "scripts/prepare_pad_wifi_inputs.py", "--output", wifi_inputs], check=True)

    if source.count(old) != 1:
        raise SystemExit("Review the changed source storage compiler flags")
    flags = ["-DXNU_PAD_DIRECT_UFS=1", "-I", str(geni_spi), "-I", str(device / "package"), "-I", str(device / "sources/ShengNovatekTouch"), "-I", str(wifi_inputs)]
    wifi_stack = os.environ.get("UNIXNU_PAD_WIFI_STACK") == "1"
    if wifi_stack:
        sys.path.insert(0, str(device / "scripts"))
        from compose_pad_wifi import compose
        wifi_package = device / "sources/UniXNU-sheng/package"
        wifi_module = device / "sources/UniXNU-sheng/drivers/Ath12kWifi"
        compose(device, wifi_inputs)
        flags += ["-DXNU_PAD_WIFI_STACK=1", "-I", str(wifi_package), "-I", str(wifi_module / "include")]
    if os.environ.get("UNIXNU_PAD_A750_GMU_DMA") == "1":
        upstream = device / "sources/UniXNU"
        flags += ["-DXNU_PAD_A750_GMU_DMA=1", "-I", str(upstream / "kits/ArmSmmu4K")]
    if os.environ.get("UNIXNU_PAD_A750_GMU_FIRMWARE") == "1":
        flags += ["-DXNU_PAD_A750_GMU_FIRMWARE=1", "-I", str(tree / "build/opd2404-a750-dma"),
                  "-I", str(os.environ.get("UNIXNU_PAD_ADRENO_SOURCE", upstream / "drivers/Adreno740")), "-I", str(upstream / "kits/AdrenoFirmware"),
                  "-I", str(upstream / "kits/AdrenoPM4"),
                  "-I", str(device / "sources/UniXNU-sm8550-common/kits/Sm8550Platform")]
    if os.environ.get("UNIXNU_PAD_A750_CLIENT_VM") == "1":
        flags.append("-DXNU_PAD_A750_CLIENT_VM=1")
    if os.environ.get("UNIXNU_PAD_A750_GRAPHICS") == "1":
        flags.append("-DXNU_PAD_A750_GRAPHICS=1")
    if os.environ.get("UNIXNU_PAD_A750_CP_TIMESTAMPS") == "1":
        flags.append("-DXNU_PAD_A750_CP_TIMESTAMPS=1")
    if os.environ.get("UNIXNU_PAD_SCOPED_IMPORTS") == "1":
        flags.append("-DXNU_PAD_A750_SCOPED_IMPORTS=1")
    if os.environ.get("UNIXNU_PAD_A750_BATCH_RETIRE") == "1":
        flags.append("-DXNU_PAD_A750_BATCH_RETIRE=1")
    source = source.replace(old, "    flags = " + repr(flags) + " + ['-DNATIVE_UFS_SOURCE_API=1',")
remove = '''    boot_log_defaults = out / 'BootLogDefaults.c'
    boot_log_defaults.write_text(weak_defaults(device_source('BootLog.c')))
'''
entry = '''               device_source('SourceRootBinding.cpp'), device_source('BootLog.c'), boot_log_defaults, device_source('BootReset.c'),'''
if source.count(remove) != 1 or source.count(entry) != 1:
    raise SystemExit("Review the changed upstream storage composition")
source = source.replace(remove, "").replace(entry, "               device_source('SourceRootBinding.cpp'),")
start = source.index("    if int(os.environ['UNIXNU_IOS_VERSION'].split('.')[0]) >= 27:\n")
end = source.index("    latency = ", start)
# These are sheng's optional log/process/radio/reset composition. Their
# peripherals, persistent log ranges and reset ownership are not selected here.
# The public storage base, UFS, RAM block, verified policies and crypto adapter
# retain the upstream recipe and target ABI checks.
source = source[:start] + source[end:]
if direct_ufs:
    protocol = (device / "sources/ShengNovatekTouch/NvtProtocol.c").read_text()
    # The NT36532 vendor clears one RESET_COMPLETE byte before enabling the
    # controller CRC. The seven-byte clear belongs to the reference variant.
    clear = "uint8_t clear[7]={0};int r;"
    if protocol.count(clear) != 1:
        raise SystemExit("Review the changed Novatek firmware reset sequence")
    protocol_view = view / "NvtProtocol.c"
    protocol_view.write_text(protocol.replace(clear, "uint8_t clear[1]={0};int r;"))
    touch_sources = [device / "package/PadTouchTransport.cpp", device / "package/PadQupSerialVote.cpp",
                     geni_spi / "GeniSpi.c", protocol_view]
    if os.environ.get("UNIXNU_PAD_IRIS33") == "1":
        sys.path.insert(0, str(device / "scripts"))
        from stage_pad_iris_firmware import board_header, stage
        iris_dir = tree / "build/opd2404-iris33"
        fw = stage(iris_dir, device / "out/power-caihong/oneplus/vpu33_4v.mbn")
        (iris_dir / "PadIrisInputs.h").write_text(board_header(fw))
        shared = device / "sources/UniXNU-sheng/package"
        iris = shared.parent / "drivers/QcomIris"
        flags = ["-DXNU_PAD_IRIS33=1", "-I", str(shared), "-I", str(iris_dir),
                 "-I", str(device / "package/iris33"), "-idirafter", str(iris / "shim"),
                 "-I", str(device / "sources/UniXNU/kits/ArmSmmu4K")]
        source = source.replace("    flags = [", "    flags = " + repr(flags) + " + [", 1)
        source = source.replace("source.name in bsd_sources", "(source.name in bsd_sources or source.name == 'PadIrisFirmware.c')")
        touch_sources.extend([device / "package/PadIrisFirmware.c",
                              device / "package/iris33/Sm8550AppsSmmu.c",
                              device / "package/iris33/PadIrisClock.c",
                              shared / "QcomMdt.c"])
        if os.environ.get("UNIXNU_PAD_A750_GMU_DMA") != "1":
            kit = device / "sources/UniXNU/kits/ArmSmmu4K"
            touch_sources.extend(kit / filename for filename in
                                 ("ArmSmmu4K.c", "ArmSmmu4KContext.c", "ArmSmmu4KMmio.c", "ArmSmmu4KProgram.c"))
    if wifi_stack:
        touch_sources.extend([device / "package/PadWifiRuntime.cpp", wifi_inputs / "WifiFirmware.c",
                              wifi_inputs / "WifiNet.cpp"])
        archive = "    archive = out / 'libShengSourceStorage.a'"
        if source.count(archive) != 1:
            raise SystemExit("Review the upstream storage archive composition")
        result = subprocess.check_output([sys.executable, device / "scripts/build_pad_ath12k.py"], text=True)
        radio_objects = [line.removeprefix("OBJ ") for line in result.splitlines() if line.startswith("OBJ ")]
        if not radio_objects or not all(Path(obj).is_file() for obj in radio_objects):
            raise SystemExit("The ath12k build returned an incomplete object list")
        source = source.replace(archive, "    objects.extend(Path(p) for p in " + repr(radio_objects) + ")\n" + archive)
    source = source.replace("    latency = ", "    sources.extend(Path(p) for p in " +
                            repr([str(p) for p in touch_sources]) + ")\n    latency = ", 1)
module = types.ModuleType("pad_source_storage_builder")
module.__file__ = str(path)
exec(compile(source, str(path), "exec"), module.__dict__)
sys.argv = [str(path), "--tree", str(tree), "--device", str(view),
            "--policy-dir", str(tree / "build/verified-root-26C5035r")]
module.main()
