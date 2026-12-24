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
        "struct HardwareTransferPort {":
            'extern "C" bool padMcqActive (void);\n'
            'extern "C" bool padMcqSlotBusy (unsigned slotIdx);\n'
            'extern "C" uint32_t padMcqSlotOcs (unsigned slotIdx);\n'
            'extern "C" uint32_t padMcqPollSlot (unsigned slotIdx);\n'
            'extern "C" void padMcqSubmit (unsigned slotIdx, const uint32_t words[8]);\n'
            'extern "C" void padIceApplyUtrd (unsigned slotIdx, uint32_t words[8]);\n'
            "struct HardwareTransferPort {",
        "  uint32_t doorbell () { seen = hostCompletionCount (slot.index); return (read32 (gHost.hc, 0x58) & slot.bit) ? 1U : 0U; }":
            '  uint32_t doorbell () { seen = hostCompletionCount (slot.index); return padMcqActive () ? padMcqPollSlot (slot.index) : ((read32 (gHost.hc, 0x58) & slot.bit) ? 1U : 0U); }',
        "  uint32_t completedOcs () {\n"
        "    if (!gListUncached) cacheInvalidate (reinterpret_cast<const uint8_t *> (reinterpret_cast<uintptr_t> (slot.utrd) & ~uintptr_t (63)), 64);\n"
        "    return *reinterpret_cast<volatile uint32_t *> (slot.utrd + 8) & 0xff;\n"
        "  }":
            "  uint32_t completedOcs () {\n"
            "    if (padMcqActive ()) return padMcqSlotOcs (slot.index);\n"
            "    if (!gListUncached) cacheInvalidate (reinterpret_cast<const uint8_t *> (reinterpret_cast<uintptr_t> (slot.utrd) & ~uintptr_t (63)), 64);\n"
            "    return *reinterpret_cast<volatile uint32_t *> (slot.utrd + 8) & 0xff;\n"
            "  }",
        "static IOReturn hostIssue (":
            "static const int kUfsExternalCacheTag = 0;\n"
            "static const void *const kUfsExternalCache = &kUfsExternalCacheTag;\n"
            "static unsigned hostBuildPrdsToTable (const void *buffer, uint64_t bytes, uint32_t *table);\n"
            "static IOReturn hostIssue (",
        "  if (read32 (gHost.hc, 0x58) & slot.bit) {\n"
        "    gHost.poisoned = true;\n"
        "    gHost.ready = false;\n"
        "    return recordTransport (kIOReturnBusy, *ocs);\n"
        "  }":
            "  if (padMcqActive () ? padMcqSlotBusy (slot.index) : ((read32 (gHost.hc, 0x58) & slot.bit) != 0U)) {\n"
            "    gHost.poisoned = true;\n"
            "    gHost.ready = false;\n"
            "    return recordTransport (kIOReturnBusy, *ocs);\n"
            "  }",
        "  uint8_t *utrd = slot.utrd;\n"
        "  uint64_t ucdPhys = slot.ucdPhys;\n"
        "  uint32_t *words = reinterpret_cast<uint32_t *> (utrd);\n"
        "  for (unsigned index = 0; index < 8; index++) {\n"
        "    words[index] = 0;\n"
        "  }\n"
        "  // I (bit 24): the completion sets IS.UTRCS and raises the interrupt (UFSHCI UTRD dword 0; Linux ufshcd UTP_REQ_DESC_INT_CMD).\n"
        "  words[0] = 0x10000000U | (direction << 25) | (hostInterruptMode () ? 1U << 24 : 0U);\n"
        "  words[2] = 0x0fU;\n"
        "  words[4] = static_cast<uint32_t> (ucdPhys);\n"
        "  words[5] = static_cast<uint32_t> (ucdPhys >> 32);\n"
        "  words[6] = (512U >> 2) | ((kRspOffset >> 2) << 16);\n"
        "  const unsigned entries = dataBytes ? (prds ? prds : 1U) : 0U;\n"
        "  words[7] = entries | ((kPrdtOffset >> 2) << 16);":
            "  uint64_t ucdPhys = slot.ucdPhys;\n"
            "  uint32_t w[8] = {};\n"
            "  // I (bit 24): the completion sets IS.UTRCS / CQIS and raises the interrupt.\n"
            "  w[0] = 0x10000000U | (direction << 25) | (hostInterruptMode () ? 1U << 24 : 0U);\n"
            "  w[2] = 0x0fU;\n"
            "  w[4] = static_cast<uint32_t> (ucdPhys);\n"
            "  w[5] = static_cast<uint32_t> (ucdPhys >> 32);\n"
            "  w[6] = (512U >> 2) | ((kRspOffset >> 2) << 16);\n"
            "  const unsigned entries = dataBytes ? (prds ? prds : 1U) : 0U;\n"
            "  w[7] = entries | ((kPrdtOffset >> 2) << 16);\n"
            "  padIceApplyUtrd (slot.index, w);\n"
            "  if (!padMcqActive ()) {\n"
            "    uint32_t *words = reinterpret_cast<uint32_t *> (slot.utrd);\n"
            "    for (unsigned index = 0; index < 8; index++) words[index] = w[index];\n"
            "  }",
        "  if (!gListUncached) cacheCivac (slot.utrd, 32);":
            "  if (!padMcqActive () && !gListUncached) cacheCivac (slot.utrd, 32);",
        "  if (dataBytes) cacheCivac (prds ? buffer : slot.data, dataBytes);":
            "  if (dataBytes && buffer != kUfsExternalCache) cacheCivac (prds ? buffer : slot.data, dataBytes);",
        "  hostWrite (0x58, slot.bit);":
            "  if (padMcqActive ()) padMcqSubmit (slot.index, w); else hostWrite (0x58, slot.bit);",
        "  if (read32 (gHost.hc, 0x58) & slot.bit) {\n"
        "    gHost.poisoned = true;\n"
        "    gHost.ready = false;\n"
        "    recordTransport (kIOReturnBusy, 15);\n"
        "    return false;\n"
        "  }":
            "  if (padMcqActive () ? padMcqSlotBusy (slot.index) : ((read32 (gHost.hc, 0x58) & slot.bit) != 0U)) {\n"
            "    gHost.poisoned = true;\n"
            "    gHost.ready = false;\n"
            "    recordTransport (kIOReturnBusy, 15);\n"
            "    return false;\n"
            "  }",
        "  if (dataBytes && direction != 1) cacheInvalidate (buffer ? buffer : slot.data, dataBytes);":
            "  if (dataBytes && direction != 1 && buffer != kUfsExternalCache) cacheInvalidate (buffer ? buffer : slot.data, dataBytes);",
        "  if (dataBytes) {\n"
        "    uint32_t *table = reinterpret_cast<uint32_t *> (slot.ucd + kPrdtOffset);\n"
        "    uint64_t sum = 0;\n"
        "    for (unsigned i = 0; i < entries; ++i) {\n"
        "      const uint64_t address = prds ? prd[i].addr : slot.dataPhys;\n"
        "      const uint32_t bytes = prds ? prd[i].bytes : dataBytes;\n"
        "      if (!bytes || bytes > kPrdMax || (bytes & 3) || (address & 3)) return kIOReturnBadArgument;\n"
        "      table[4 * i] = static_cast<uint32_t> (address);\n"
        "      table[4 * i + 1] = static_cast<uint32_t> (address >> 32);\n"
        "      table[4 * i + 2] = 0;\n"
        "      table[4 * i + 3] = bytes - 1;\n"
        "      sum += bytes;\n"
        "    }\n"
        "    if (sum != dataBytes) return kIOReturnBadArgument;\n"
        "  }":
            "  if (dataBytes) {\n"
            "    uint32_t *table = reinterpret_cast<uint32_t *> (slot.ucd + kPrdtOffset);\n"
            "    if (prds && !prd) {\n"
            "      if (hostBuildPrdsToTable (buffer, dataBytes, table) != prds) return kIOReturnBadArgument;\n"
            "    } else {\n"
            "      uint64_t sum = 0;\n"
            "      for (unsigned i = 0; i < entries; ++i) {\n"
            "        const uint64_t address = prds ? prd[i].addr : slot.dataPhys;\n"
            "        const uint32_t bytes = prds ? prd[i].bytes : dataBytes;\n"
            "        if (!bytes || bytes > kPrdMax || (bytes & 3) || (address & 3)) return kIOReturnBadArgument;\n"
            "        table[4 * i] = static_cast<uint32_t> (address);\n"
            "        table[4 * i + 1] = static_cast<uint32_t> (address >> 32);\n"
            "        table[4 * i + 2] = 0;\n"
            "        table[4 * i + 3] = bytes - 1;\n"
            "        sum += bytes;\n"
            "      }\n"
            "      if (sum != dataBytes) return kIOReturnBadArgument;\n"
            "    }\n"
            "  }",
        "static unsigned hostBuildPrds (const void *buffer, uint64_t bytes, UfsPrd *prd)\n"
        "{\n"
        "  if (!gZeroCopy || (reinterpret_cast<uintptr_t> (buffer) & 4095) || !bytes || (bytes & 4095) || bytes > kXferMax) return 0;\n"
        "  unsigned count = 0;\n"
        "  for (uint64_t at = 0; at < bytes; at += 4096) {\n"
        "    const uint64_t address = hostDmaAddress (static_cast<const uint8_t *> (buffer) + at);\n"
        "    if (!address || (address & 4095)) return 0;\n"
        "    if (count && prd[count - 1].addr + prd[count - 1].bytes == address && prd[count - 1].bytes + 4096 <= kPrdMax) {\n"
        "      prd[count - 1].bytes += 4096;\n"
        "    } else {\n"
        "      if (count == kMaxPrds) return 0;\n"
        "      prd[count].addr = address; prd[count].bytes = 4096; ++count;\n"
        "    }\n"
        "  }\n"
        "  return count;\n"
        "}\n\n"
        "// Read `blocks` 4096-byte blocks of LUN `lun` starting at `lba` into dst: one command of up to kXferMax straight into dst when it\n"
        "// qualifies for zero copy, else commands of up to kDataMax through the slot's data area.\n"
        "static IOReturn hostRead4k (uint8_t lun, uint64_t lba, uint32_t blocks, void *dst)\n"
        "{\n"
        "  if (!gHost.ready || !dst || !blocks || lba > 0xffffffffULL - (blocks - 1)) {\n"
        "    return kIOReturnBadArgument;\n"
        "  }\n"
        "  UfsPrd prd[kMaxPrds];\n"
        "  const unsigned prds = blocks <= kXferMax / 4096 ? hostBuildPrds (dst, uint64_t (blocks) * 4096, prd) : 0;\n"
        "  if (!prds && blocks > kDataMax / 4096) {\n"
        "    // Beyond one command: pieces of kXferMax (each tried for zero copy again), or of kDataMax through the data area.\n"
        "    const uint32_t step = blocks > kXferMax / 4096 ? kXferMax / 4096 : kDataMax / 4096;\n"
        "    for (uint32_t done = 0; done < blocks; done += step) {\n"
        "      const uint32_t chunk = blocks - done > step ? step : blocks - done;\n"
        "      IOReturn status = hostRead4k (lun, lba + done, chunk, static_cast<uint8_t *> (dst) + uint64_t (done) * 4096);\n"
        "      if (status != kIOReturnSuccess) return status;\n"
        "    }\n"
        "    return kIOReturnSuccess;\n"
        "  }\n"
        "  bool pooled;\n"
        "  const UfsSlot slot = hostSlotTake (&pooled);\n"
        "  gRootDiagnostic.lba = lba;\n"
        "  __atomic_fetch_add (prds ? &gDirectCommands : &gStagedCommands, 1, __ATOMIC_RELAXED);\n"
        "  uint8_t cdb[10] = { 0x28, 0, uint8_t (lba >> 24), uint8_t (lba >> 16), uint8_t (lba >> 8), uint8_t (lba),\n"
        "                      0, uint8_t (blocks >> 8), uint8_t (blocks), 0 };\n"
        "  uint32_t scsi = 0;\n"
        "  IOReturn status;\n"
        "  for (unsigned attempt = 0;; ++attempt) {\n"
        "    status = hostScsiDir (slot, lun, cdb, 10, 2, blocks * 4096U, 1000000, &scsi, prds ? prd : nullptr, prds, prds ? dst : nullptr);\n"
        "    if (!hostRetryable (status, scsi, attempt)) break;\n"
        "  }\n"
        "  if (status == kIOReturnSuccess && !prds) {\n"
        "    memcpy (dst, slot.data, blocks * 4096U);\n"
        "  }\n"
        "  hostSlotGive (slot, pooled);\n"
        "  return status;\n"
        "}":
            "static unsigned hostBuildPrdsToTable (const void *buffer, uint64_t bytes, uint32_t *table)\n"
            "{\n"
            "  if (!gZeroCopy || (reinterpret_cast<uintptr_t> (buffer) & 4095) || !bytes || (bytes & 4095) || bytes > kXferMax) return 0;\n"
            "  unsigned count = 0;\n"
            "  uint64_t prevAddr = 0;\n"
            "  uint32_t prevBytes = 0;\n"
            "  for (uint64_t at = 0; at < bytes; at += 4096) {\n"
            "    const uint64_t address = hostDmaAddress (static_cast<const uint8_t *> (buffer) + at);\n"
            "    if (!address || (address & 4095)) return 0;\n"
            "    if (count && prevAddr + prevBytes == address && prevBytes + 4096 <= kPrdMax) {\n"
            "      prevBytes += 4096;\n"
            "      if (table) table[4 * (count - 1) + 3] = prevBytes - 1;\n"
            "    } else {\n"
            "      if (count == kMaxPrds) return 0;\n"
            "      prevAddr = address;\n"
            "      prevBytes = 4096;\n"
            "      if (table) {\n"
            "        table[4 * count] = static_cast<uint32_t> (address);\n"
            "        table[4 * count + 1] = static_cast<uint32_t> (address >> 32);\n"
            "        table[4 * count + 2] = 0;\n"
            "        table[4 * count + 3] = 4095U;\n"
            "      }\n"
            "      ++count;\n"
            "    }\n"
            "  }\n"
            "  return count;\n"
            "}\n\n"
            "// Read `blocks` 4096-byte blocks of LUN `lun` starting at `lba` into dst: iterative (ShengUfs PR #22, no stack PRD array/recursion).\n"
            "static IOReturn hostRead4k (uint8_t lun, uint64_t lba, uint32_t blocks, void *dst)\n"
            "{\n"
            "  if (!gHost.ready || !dst || !blocks || lba > 0xffffffffULL - (blocks - 1)) {\n"
            "    return kIOReturnBadArgument;\n"
            "  }\n"
            "  uint32_t done = 0;\n"
            "  while (done < blocks) {\n"
            "    const uint32_t rem = blocks - done;\n"
            "    uint32_t chunk = rem > kXferMax / 4096 ? kXferMax / 4096 : rem;\n"
            "    uint8_t *curDst = static_cast<uint8_t *> (dst) + uint64_t (done) * 4096;\n"
            "    unsigned prds = hostBuildPrdsToTable (curDst, uint64_t (chunk) * 4096, nullptr);\n"
            "    if (!prds && chunk > kDataMax / 4096) {\n"
            "      chunk = kDataMax / 4096;\n"
            "      prds = hostBuildPrdsToTable (curDst, uint64_t (chunk) * 4096, nullptr);\n"
            "    }\n"
            "    const uint64_t curLba = lba + done;\n"
            "    bool pooled;\n"
            "    const UfsSlot slot = hostSlotTake (&pooled);\n"
            "    gRootDiagnostic.lba = curLba;\n"
            "    __atomic_fetch_add (prds ? &gDirectCommands : &gStagedCommands, 1, __ATOMIC_RELAXED);\n"
            "    uint8_t cdb[10] = { 0x28, 0, uint8_t (curLba >> 24), uint8_t (curLba >> 16), uint8_t (curLba >> 8), uint8_t (curLba),\n"
            "                        0, uint8_t (chunk >> 8), uint8_t (chunk), 0 };\n"
            "    uint32_t scsi = 0;\n"
            "    IOReturn status;\n"
            "    for (unsigned attempt = 0;; ++attempt) {\n"
            "      status = hostScsiDir (slot, lun, cdb, 10, 2, chunk * 4096U, 10000000, &scsi, nullptr, prds, prds ? curDst : nullptr);\n"
            "      if (!hostRetryable (status, scsi, attempt)) break;\n"
            "    }\n"
            "    if (status == kIOReturnSuccess && !prds) {\n"
            "      memcpy (curDst, slot.data, chunk * 4096U);\n"
            "    }\n"
            "    hostSlotGive (slot, pooled);\n"
            "    if (status != kIOReturnSuccess) return status;\n"
            "    done += chunk;\n"
            "  }\n"
            "  return kIOReturnSuccess;\n"
            "}",
        "// WRITE(10) of `blocks` 4096-byte blocks from src to lba on LUN 0; the range must lie inside one open window.\n"
        "static IOReturn hostWrite4k (uint8_t lun, uint64_t lba, uint32_t blocks, const void *src, bool fua = false)\n"
        "{\n"
        "  if (!gHost.ready || !src || !blocks || blocks > kXferMax / 4096 || lun != 0 || !hostInWindow (lba, blocks)) {\n"
        "    return kIOReturnBadArgument;\n"
        "  }\n"
        "  UfsPrd prd[kMaxPrds];\n"
        "  const unsigned prds = hostBuildPrds (src, uint64_t (blocks) * 4096, prd);\n"
        "  if (!prds && blocks > kDataMax / 4096) {\n"
        "    for (uint32_t done = 0; done < blocks; done += kDataMax / 4096) {\n"
        "      const uint32_t chunk = blocks - done > kDataMax / 4096 ? kDataMax / 4096 : blocks - done;\n"
        "      IOReturn status = hostWrite4k (lun, lba + done, chunk, static_cast<const uint8_t *> (src) + uint64_t (done) * 4096, fua);\n"
        "      if (status != kIOReturnSuccess) return status;\n"
        "    }\n"
        "    return kIOReturnSuccess;\n"
        "  }\n"
        "  bool pooled;\n"
        "  const UfsSlot slot = hostSlotTake (&pooled);\n"
        "  gRootDiagnostic.lba = lba;\n"
        "  __atomic_fetch_add (prds ? &gDirectCommands : &gStagedCommands, 1, __ATOMIC_RELAXED);\n"
        "  if (!prds) memcpy (slot.data, src, blocks * 4096U);\n"
        "  uint8_t cdb[10] = { 0x2a, uint8_t (fua ? 0x08 : 0), uint8_t (lba >> 24), uint8_t (lba >> 16), uint8_t (lba >> 8), uint8_t (lba),\n"
        "                      0, uint8_t (blocks >> 8), uint8_t (blocks), 0 };\n"
        "  uint32_t scsi = 0;\n"
        "  IOReturn status;\n"
        "  for (unsigned attempt = 0;; ++attempt) {\n"
        "    status = hostScsiDir (slot, 0, cdb, 10, 1, blocks * 4096U, 2000000, &scsi, prds ? prd : nullptr, prds, prds ? src : nullptr);\n"
        "    if (!hostRetryable (status, scsi, attempt)) break;\n"
        "  }\n"
        "  hostSlotGive (slot, pooled);\n"
        "  return status;\n"
        "}":
            "// WRITE(10) of `blocks` 4096-byte blocks from src to lba on LUN 0; iterative (ShengUfs PR #22).\n"
            "static IOReturn hostWrite4k (uint8_t lun, uint64_t lba, uint32_t blocks, const void *src, bool fua = false)\n"
            "{\n"
            "  if (!gHost.ready || !src || !blocks || blocks > kXferMax / 4096 || lun != 0 || !hostInWindow (lba, blocks)) {\n"
            "    return kIOReturnBadArgument;\n"
            "  }\n"
            "  uint32_t done = 0;\n"
            "  while (done < blocks) {\n"
            "    const uint32_t rem = blocks - done;\n"
            "    uint32_t chunk = rem;\n"
            "    const uint8_t *curSrc = static_cast<const uint8_t *> (src) + uint64_t (done) * 4096;\n"
            "    unsigned prds = hostBuildPrdsToTable (curSrc, uint64_t (chunk) * 4096, nullptr);\n"
            "    if (!prds && chunk > kDataMax / 4096) {\n"
            "      chunk = kDataMax / 4096;\n"
            "      prds = hostBuildPrdsToTable (curSrc, uint64_t (chunk) * 4096, nullptr);\n"
            "    }\n"
            "    const uint64_t curLba = lba + done;\n"
            "    bool pooled;\n"
            "    const UfsSlot slot = hostSlotTake (&pooled);\n"
            "    gRootDiagnostic.lba = curLba;\n"
            "    __atomic_fetch_add (prds ? &gDirectCommands : &gStagedCommands, 1, __ATOMIC_RELAXED);\n"
            "    if (!prds) memcpy (slot.data, curSrc, chunk * 4096U);\n"
            "    uint8_t cdb[10] = { 0x2a, uint8_t (fua ? 0x08 : 0), uint8_t (curLba >> 24), uint8_t (curLba >> 16), uint8_t (curLba >> 8), uint8_t (curLba),\n"
            "                        0, uint8_t (chunk >> 8), uint8_t (chunk), 0 };\n"
            "    uint32_t scsi = 0;\n"
            "    IOReturn status;\n"
            "    for (unsigned attempt = 0;; ++attempt) {\n"
            "      status = hostScsiDir (slot, 0, cdb, 10, 1, chunk * 4096U, 15000000, &scsi, nullptr, prds, prds ? curSrc : nullptr);\n"
            "      if (!hostRetryable (status, scsi, attempt)) break;\n"
            "    }\n"
            "    hostSlotGive (slot, pooled);\n"
            "    if (status != kIOReturnSuccess) return status;\n"
            "    done += chunk;\n"
            "  }\n"
            "  return kIOReturnSuccess;\n"
            "}",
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
        "#include <IOKit/storage/IOStorageProtocolCharacteristics.h>":
            "#include <IOKit/storage/IOStorageProtocolCharacteristics.h>\n"
            "#include <IOKit/storage/IOStorageControllerCharacteristics.h>\n"
            "#include <libkern/crypto/aesxts.h>\n"
            '#include "PadQualcommScm.h"\n'
            'extern "C" bool padUfsIceReady (void);',
        "constexpr uint32_t kDpuWindow = 0x10000000U, kDpuSlots = 4, kDpuSlotBytes = 32U << 20, kDpuSlotTables = kDpuSlotBytes >> 21;":
            "constexpr uint32_t kDpuWindow = 0x10000000U, kDpuSlots = 20, kDpuSlotBytes = 64U << 20, kDpuSlotTables = kDpuSlotBytes >> 21;\n"
            "static constexpr size_t kDpuL3Base = 3U * 512U;\n"
            "static uint32_t gDpuSlotPages[kDpuSlots];\n"
            "static uintptr_t gDpuSmmuBase;\n"
            "static uint32_t gDpuBank, gDpuSmrSlot = 0xffffffffU, gDpuOutputSize;\n"
            "static uint64_t gDpuL1Pa;\n"
            "static bool gDpuColdBind;\n"
            "static uint32_t gDpuTlbStats[3];",
        "static bool dpuTlbFlush (uintptr_t cb)\n{\n  write32 (cb, 0x618, 0); write32 (cb, 0x7f0, 0);   // TLBIALL, TLBSYNC\n  __asm__ volatile (\"dsb sy\" ::: \"memory\");\n  for (unsigned spin = 0; spin < 100000; ++spin) if (!(read32 (cb, 0x7f4) & 1)) return true;\n  return false;\n}":
            "static bool dpuTlbFlush (uintptr_t cb)\n{\n  write32 (cb, 0x618, 0); write32 (cb, 0x7f0, 0);   // TLBIALL, TLBSYNC\n  __asm__ volatile (\"dsb sy\" ::: \"memory\");\n  for (unsigned spin = 0; spin < 100000; ++spin) if (!(read32 (cb, 0x7f4) & 1)) return true;\n  return false;\n}\n"
            "static bool dpuTlbFlushRange (uintptr_t cb, uint32_t iova, unsigned count)\n{\n"
            "  if (!count) return true;\n"
            "  if (count <= 64U) {\n"
            "    for (unsigned i = 0; i < count; ++i)\n"
            "      *reinterpret_cast<volatile uint64_t *> (cb + 0x620) = uint64_t ((iova + i * 4096U) >> 12);\n"
            "    write32 (cb, 0x7f0, 0);\n"
            "    __asm__ volatile (\"dsb sy\" ::: \"memory\");\n"
            "    ++gDpuTlbStats[0];\n"
            "    for (unsigned spin = 0; spin < 100000; ++spin) if (!(read32 (cb, 0x7f4) & 1)) return true;\n"
            "    return false;\n"
            "  }\n"
            "  ++gDpuTlbStats[1];\n"
            "  return dpuTlbFlush (cb);\n}",
        "    if (scanout && found != 0xffffffffU && bank < banks && ((native_ufs_dpu_smmu[6] >> 16) & 3) == 0 && !(native_ufs_dpu_smmu[9] & 1) &&\n"
        "        ((native_ufs_dpu_smmu[7] >> 16) & 3) == 1) {\n"
        "      dpuEnable (s, s + (pages + bank) * 4096, bank, native_ufs_dpu_smmu[9]);\n"
        "    } else if (scanout) {\n"
        "      native_ufs_dpu_state = 0xdead0001U;\n"
        "    }":
            "    if (scanout && found != 0xffffffffU && bank < banks && ((native_ufs_dpu_smmu[6] >> 16) & 3) == 0 && !(native_ufs_dpu_smmu[9] & 1) &&\n"
            "        ((native_ufs_dpu_smmu[7] >> 16) & 3) == 1) {\n"
            "      gDpuSmrSlot = found & 0xffffU; gDpuColdBind = false;\n"
            "      dpuEnable (s, s + (pages + bank) * 4096, bank, native_ufs_dpu_smmu[9]);\n"
            "    } else if (scanout && found == 0xffffffffU && groups > 0 && banks > 0 && (pages + banks) * 4096 <= 0xd0000) {\n"
            "      unsigned pickSmr = 0xffffffffU, pickBank = 0xffffffffU;\n"
            "      bool collision = false;\n"
            "      for (unsigned i = 0; i < groups; ++i) {\n"
            "        const uint32_t smr = read32 (s, 0x800 + 4 * i);\n"
            "        if (smr & 0x80000000U) {\n"
            "          const uint32_t cmp = ~(smr >> 16) & 0x7fffU;\n"
            "          if (!((smr ^ 0x1c00U) & cmp) || !((smr ^ 0x1c02U) & cmp)) collision = true;\n"
            "        } else if (pickSmr == 0xffffffffU || i == 4U) {\n"
            "          pickSmr = i;\n"
            "        }\n"
            "      }\n"
            "      auto bankFree = [&] (unsigned b) -> bool {\n"
            "        if (b >= banks || (read32 (s, 0x1800 + 4 * b) & 1U)) return false;\n"
            "        const uintptr_t cb = s + (pages + b) * 4096;\n"
            "        if (read32 (cb, 0x0) & 1U) return false;\n"
            "        for (unsigned i = 0; i < groups; ++i) {\n"
            "          if ((read32 (s, 0x800 + 4 * i) & 0x80000000U) && (read32 (s, 0xc00 + 4 * i) & 0x300ffU) == b) return false;\n"
            "        }\n"
            "        return true;\n"
            "      };\n"
            "      if (bankFree (4U)) pickBank = 4U;\n"
            "      else for (unsigned b = 0; b < banks && pickBank == 0xffffffffU; ++b) if (bankFree (b)) pickBank = b;\n"
            "      if (!collision && pickSmr != 0xffffffffU && pickBank != 0xffffffffU) {\n"
            "        write32 (s, 0x1800 + 4 * pickBank, 1U);\n"
            "        write32 (s, 0x1000 + 4 * pickBank, 1U << 16);\n"
            "        write32 (s, 0xc00 + 4 * pickSmr, pickBank);\n"
            "        write32 (s, 0x800 + 4 * pickSmr, 0x80021c00U);\n"
            "        __asm__ volatile (\"dsb sy\" ::: \"memory\");\n"
            "        gDpuSmrSlot = pickSmr; gDpuColdBind = true;\n"
            "        dpuEnable (s, s + (pages + pickBank) * 4096, pickBank, 0U);\n"
            "      } else {\n"
            "        native_ufs_dpu_state = 0xdead0013U;\n"
            "      }\n"
            "    } else if (scanout) {\n"
            "      native_ufs_dpu_state = 0xdead0001U;\n"
            "    }",
        "write32 (cb, 0x10, 5U | (7U << 15));": "write32 (cb, 0x10, outputSize | (7U << 15));",
        'PE_parse_boot_argn ("dpu-scanout", &scanout, sizeof (scanout));':
            'PE_get_default("opd2404-dpu-scanout", &scanout, sizeof(scanout));',
        "  if (!gDpuTables || slot >= kDpuSlots || count > kDpuSlotBytes / 4096) return 0;\n"
        "  uint64_t *l3 = gDpuTables + 1024 + static_cast<size_t> (slot) * kDpuSlotTables * 512;\n"
        "  const uint64_t attrs = (1ULL << 10) | (1ULL << 6);\n"
        "  for (unsigned i = 0; i < kDpuSlotTables * 512; ++i) {\n"
        "    if (i < count && (pages[i] & 0xfff)) return 0;\n"
        "    l3[i] = i < count ? (pages[i] | attrs | 3) : 0;\n"
        "  }\n"
        "  dpuClean (l3, kDpuSlotTables * 4096);\n"
        "  IOLockLock (gDpuLock);\n"
        "  const bool synced = dpuTlbFlush (gDpuCb);\n"
        "  IOLockUnlock (gDpuLock);":
            "  if (!gDpuTables || !gDpuLock || !gDpuCb || (count && !pages) || slot >= kDpuSlots || slot == 12 || (slot == 13 && count > 1) || count > kDpuSlotBytes / 4096) return 0;\n"
            "  for (unsigned i = 0; i < count; ++i) if (!pages[i] || (pages[i] & 4095) || pages[i] >= (1ull << 36)) return 0;\n"
            "  uint64_t *l3 = gDpuTables + kDpuL3Base + static_cast<size_t> (slot) * kDpuSlotTables * 512;\n"
            "  constexpr uint64_t attrs = (3ull << 53) | (1u << 10) | (3u << 6) | 3u;\n"
            "  IOLockLock (gDpuLock);\n"
            "  const unsigned prev = gDpuSlotPages[slot];\n"
            "  const unsigned span = count > prev ? count : prev;\n"
            "  for (unsigned i = 0; i < count; ++i) l3[i] = pages[i] | attrs;\n"
            "  for (unsigned i = count; i < prev; ++i) l3[i] = 0;\n"
            "  if (span) dpuClean (l3, (size_t (span) * 8U + 63U) & ~size_t (63U));\n"
            "  const bool synced = dpuTlbFlushRange (gDpuCb, kDpuWindow + slot * kDpuSlotBytes, span);\n"
            "  gDpuSlotPages[slot] = count;\n"
            "  IOLockUnlock (gDpuLock);",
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
            "    OSDictionary *features = OSDictionary::withCapacity (2);\n"
            "    if (features &&\n"
            "        features->setObject (kIOStorageFeatureUnmap, kOSBooleanTrue) &&\n"
            "        features->setObject (kIOStorageFeatureForceUnitAccess, kOSBooleanTrue)) {\n"
            "      setProperty (kIOStorageFeaturesKey, features);\n"
            "    }\n"
            "    OSSafeReleaseNULL (features);\n"
            "    if (padUfsIceReady ()) {\n"
            "      uint32_t advIce = 0;\n"
            '      PE_parse_boot_argn ("opd2404-ufs-ice-advertise", &advIce, sizeof (advIce));\n'
            "      if (advIce) {\n"
            "        OSDictionary *ctrl = OSDictionary::withCapacity (1);\n"
            "        OSString *encType = OSString::withCString (kIOPropertyAESXTSKey);\n"
            "        if (ctrl && encType && ctrl->setObject (kIOPropertyEncryptionTypeKey, encType)) {\n"
            "          setProperty (kIOPropertyControllerCharacteristicsKey, ctrl);\n"
            "        }\n"
            "        OSSafeReleaseNULL (encType);\n"
            "        OSSafeReleaseNULL (ctrl);\n"
            "      }\n"
            "    }\n"
            "  }\n"
            "  online = true;\n  registerService ();",
        "static void hostInterrupt (void *)\n{":
            'extern "C" bool padMcqInterrupt (void);\n'
            'extern "C" bool padUfsAsyncIrqClaim (unsigned slotIdx, uint32_t entryBit);\n'
            'extern "C" void padUfsAsyncIrqFlushWake (void);\n'
            "static void hostInterrupt (void *)\n{\n"
            "  if (padMcqInterrupt ()) return;",
        "    if (slot < 0) continue;\n"
        "    uint64_t clear = 0;\n"
        "    __atomic_compare_exchange_n (&gSlotDoneAt[slot], &clear, now, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);\n"
        "    __atomic_add_fetch (&gSlotGen[slot], 1, __ATOMIC_RELEASE);\n"
        "    thread_wakeup ((event_t) (uintptr_t) &gSlotGen[slot]);\n"
        "  }":
            "    if (slot < 0) continue;\n"
            "    if (padUfsAsyncIrqClaim (static_cast<unsigned> (slot), 1U << entry)) continue;\n"
            "    uint64_t clear = 0;\n"
            "    __atomic_compare_exchange_n (&gSlotDoneAt[slot], &clear, now, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);\n"
            "    __atomic_add_fetch (&gSlotGen[slot], 1, __ATOMIC_RELEASE);\n"
            "    thread_wakeup ((event_t) (uintptr_t) &gSlotGen[slot]);\n"
            "  }\n"
            "  padUfsAsyncIrqFlushWake ();",
        "  gRootDiagnostic.cba2r = read32 (smmu, 0x1800 + 4 * bank);":
            "  gRootDiagnostic.cba2r = read32 (smmu, 0x1800 + 4 * bank);\n"
            "  if (inherited && (smr != plan.smr || s2cr != plan.s2cr ||\n"
            "      !padUfsIdentityContext (cbar, gRootDiagnostic.cba2r, sctlr)))\n"
            '    failure = "firmware UFS stream changed during handoff";',
        "  uint64_t absolute = 0;": "  bool dataPartition = false;\n  IOReturn dataIo (IOMemoryDescriptor *, UInt64, UInt64, IOStorageAttributes *, IOStorageCompletion *);\n  uint64_t absolute = 0;",
        "  bool configure (const char *name, uint64_t absoluteOffset, uint64_t size);":
            "  bool configure (const char *name, uint64_t absoluteOffset, uint64_t size, bool data = false);\n"
            "  bool isDataPartition () const { return dataPartition; }\n"
            "  IOReturn doUnmap (IOBlockStorageDeviceExtent *, UInt32, IOStorageUnmapOptions = 0) override;",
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
        "IOReturn NativeUfsBlock::doAsyncReadWrite (IOMemoryDescriptor *buffer, UInt64 block, UInt64 count,\n"
        "                                           IOStorageAttributes *, IOStorageCompletion *completion)":
            "IOReturn NativeUfsBlock::doAsyncReadWrite (IOMemoryDescriptor *buffer, UInt64 block, UInt64 count,\n"
            "                                           IOStorageAttributes *attributes, IOStorageCompletion *completion)",
        "  if (!buffer || !completion || !completion->action || !count || block >= bytes / 512 ||":
            "  if (dataPartition) return dataIo (buffer, block, count, attributes, completion);\n  if (!buffer || !completion || !completion->action || !count || block >= bytes / 512 ||",
        "  if (tableBytes < manifestBytes || tableBytes > UINT64_MAX - 4096) {\n"
        '    gRootDiagnostic.stage = "policy size overflow";\n'
        "    return false;\n"
        "  }\n"
        "  verifiedStorageBytes = tableBytes + 4096;":
            "  if (tableBytes < manifestBytes || tableBytes > UINT64_MAX - PAGE_SIZE) {\n"
            '    gRootDiagnostic.stage = "policy size overflow";\n'
            "    return false;\n"
            "  }\n"
            "  verifiedStorageBytes = tableBytes + PAGE_SIZE;",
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
                 ("PadDpuWbMap.inc", "PadUfsMcq.inc", "PadUfsIce.inc", "DirectUfsData.inc", "PadA750ClockObserve.inc", "PadA750SmmuObserve.inc",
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
    smmu_pr6 = device / ".cache/pad-metal-linux/opd2404-smmu4k-pr6"
    smmu_dir = smmu_pr6 if (smmu_pr6 / "ArmSmmu4KLive.h").exists() else device / "sources/UniXNU/kits/ArmSmmu4K"
    if os.environ.get("UNIXNU_PAD_A750_GMU_DMA") == "1":
        upstream = device / "sources/UniXNU"
        flags += ["-DXNU_PAD_A750_GMU_DMA=1", "-I", str(smmu_dir)]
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
    # NativeRamBlock places six 4 KiB zero-filled static const arrays into __TEXT,__const
    # on Mach-O, consuming 24 KiB of the fixed __PRELINK_TEXT prelink hole. Drop const on
    # those generated-view copies (leaving sources/ untouched) so they live in __DATA,__bss.
    ramblock_view = tree / "build/opd2404-direct-ufs/RamBlock"
    shutil.copytree(tree / "drivers/RamBlock", ramblock_view, dirs_exist_ok=True, ignore=shutil.ignore_patterns(".git"))
    for rb_name in ("NativeRamBlock.cpp", "DirectDisk.h", "SeedDisk.h", "SparseDisk.h"):
        rb_file = ramblock_view / rb_name
        rb_text = rb_file.read_text()
        rb_new = rb_text.replace("static const uint8_t zero[4096]", "static uint8_t zero[4096]")
        if rb_new == rb_text:
            raise SystemExit(f"Review the changed RamBlock zero buffer in {rb_name}")
        rb_file.write_text(rb_new)
    rb_old = "ROOT / 'drivers/RamBlock/NativeRamBlock.cpp'"
    if source.count(rb_old) != 1:
        raise SystemExit("Review the changed RamBlock entry in build-sheng-source-storage.py")
    source = source.replace(rb_old, f"Path({str(ramblock_view / 'NativeRamBlock.cpp')!r})")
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
                 "-I", str(smmu_dir)]
        source = source.replace("    flags = [", "    flags = " + repr(flags) + " + [", 1)
        source = source.replace("source.name in bsd_sources", "(source.name in bsd_sources or source.name == 'PadIrisFirmware.c')")
        touch_sources.extend([device / "package/PadIrisFirmware.c",
                              device / "package/iris33/Sm8550AppsSmmu.c",
                              device / "package/iris33/PadIrisClock.c",
                              shared / "QcomMdt.c"])
        if os.environ.get("UNIXNU_PAD_A750_GMU_DMA") != "1":
            kit = smmu_dir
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
policy_build = os.environ.get("UNIXNU_IPSW_BUILD", "26C5035r")
sys.argv = [str(path), "--tree", str(tree), "--device", str(view),
            "--policy-dir", str(tree / f"build/verified-root-{policy_build}")]
module.main()
