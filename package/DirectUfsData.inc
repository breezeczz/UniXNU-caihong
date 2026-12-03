// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included by this board's build of ShengUfs, after the unchanged transport.
static constexpr uint64_t kPadBootBlocks = 262144;
static constexpr uint64_t kPadRootBlocks = 4456448;
static constexpr uint64_t kPadMinDataBlocks = 21495808;
static constexpr uint64_t kPadDataLast = 123785983;

// Zero-copy pipelined PRD DMA path directly from IOMemoryDescriptor physical segments.
// Returns blocks completed (> 0) on success, 0 if the buffer cannot use zero-copy
// (caller falls back to bounce), or -1 on hardware I/O error.
extern "C" vm_offset_t phystokv (uint64_t pa);
extern "C" boolean_t pmap_valid_address (uint64_t physical);
extern "C" volatile int opd2404_ufs_zerocopy_enable = 1;
extern "C" volatile int opd2404_ufs_coherent_enable = 0;
extern "C" volatile int opd2404_ufs_coherent_probed = 0;
extern "C" volatile uint64_t opd2404_ufs_pipe_waves = 0;
extern "C" volatile uint64_t opd2404_ufs_pipe_cmds = 0;
// Per-slot PRD tables in static BSS (32 KiB) so dataIo() uses < 300 bytes of kernel stack
// inside deep APFS -> IOBlockStorageDriver call chains (prevents 16 KiB stack overflow).
static UfsPrd gPadSlotPrds[kSlots][kMaxPrds];

static void padCacheCleanOnly (const void *start, size_t length)
{
  uintptr_t address = reinterpret_cast<uintptr_t> (start) & ~uintptr_t (63);
  uintptr_t end = reinterpret_cast<uintptr_t> (start) + length;
  for (; address < end; address += 64) {
    __asm__ volatile ("dc cvac, %0" :: "r" (address) : "memory");
  }
  __asm__ volatile ("dsb sy" ::: "memory");
}

static bool padCacheOpPhysical (uint64_t pa, uint32_t bytes, unsigned op)
{
  // op: 0 = CIVAC (read pre-DMA), 1 = IVAC (read post-DMA), 2 = CVAC (write pre-DMA)
  uint64_t at = pa;
  uint32_t rem = bytes;
  while (rem) {
    const uint32_t pageOff = static_cast<uint32_t> (at & 16383ULL);
    uint32_t chunk = 16384U - pageOff;
    if (chunk > rem) chunk = rem;
    if (!pmap_valid_address (at)) return false;
    const uintptr_t kv = phystokv (at);
    if (!kv) return false;
    if (op == 1) {
      cacheInvalidate (reinterpret_cast<const void *> (kv), chunk);
    } else if (op == 2) {
      padCacheCleanOnly (reinterpret_cast<const void *> (kv), chunk);
    } else {
      cacheCivac (reinterpret_cast<const void *> (kv), chunk);
    }
    at += chunk;
    rem -= chunk;
  }
  return true;
}

static bool padBuildBufferPrds (IOMemoryDescriptor *buffer, uint64_t offset, uint64_t totalBytes,
                                bool needPhysValid, UfsPrd *prd, unsigned *outCount)
{
  unsigned count = 0;
  for (uint64_t at = 0; at < totalBytes; ) {
    IOByteCount segLen = 0;
    const addr64_t phys = buffer->getPhysicalSegment (offset + at, &segLen, kIOMemoryMapperNone);
    if (!phys || (phys & 4095) || segLen < 4096 || phys >= gDmaLimit) return false;
    uint64_t avail = totalBytes - at;
    if (segLen < avail) avail = segLen;
    if (gDmaLimit - phys < avail) avail = gDmaLimit - phys;
    avail &= ~4095ULL;
    if (!avail) return false;
    uint64_t cur = phys;
    uint64_t rem = avail;
    while (rem) {
      const uint32_t piece = static_cast<uint32_t> (rem > kPrdMax ? kPrdMax : rem);
      if (needPhysValid) {
        for (uint32_t off = 0; off < piece; ) {
          const uint32_t pageOff = static_cast<uint32_t> ((cur + off) & 16383ULL);
          uint32_t step = 16384U - pageOff;
          if (step > piece - off) step = piece - off;
          if (!pmap_valid_address (cur + off) || !phystokv (cur + off)) return false;
          off += step;
        }
      }
      if (count && prd[count - 1].addr + prd[count - 1].bytes == cur &&
          prd[count - 1].bytes + piece <= kPrdMax) {
        prd[count - 1].bytes += piece;
      } else {
        if (count == kMaxPrds) return false;
        prd[count].addr = cur;
        prd[count].bytes = piece;
        ++count;
      }
      cur += piece;
      rem -= piece;
    }
    at += avail;
  }
  if (!count) return false;
  *outCount = count;
  return true;
}

static bool padSlotTryTake (UfsSlot *out, uint32_t busyCap)
{
  if (gHostPanic || !gSlotLock) return false;
  IOLockLock (gSlotLock);
  if (!gSlotFree || gSlotsBusy >= busyCap) {
    IOLockUnlock (gSlotLock);
    return false;
  }
  const unsigned index = static_cast<unsigned> (__builtin_ctz (gSlotFree));
  gSlotFree &= ~(1U << index);
  if (++gSlotsBusy > gSlotsPeak) gSlotsPeak = gSlotsBusy;
  IOLockUnlock (gSlotLock);
  *out = ufsSlot (index);
  return true;
}

// Generous SCSI timeouts matching Linux ufshcd flash-GC headroom (prevents
// false transport poison during high-temperature UFS 4.0 NAND GC / SLC flush).
static constexpr uint32_t kPadReadTimeoutUs = 10000000U;
static constexpr uint32_t kPadWriteTimeoutUs = 15000000U;

static int padDataDirectIoSingle (IOMemoryDescriptor *buffer, uint64_t offset, uint64_t rel, uint32_t blocks, bool write)
{
  if (!gHost.ready || !gZeroCopy || !__atomic_load_n (&opd2404_ufs_zerocopy_enable, __ATOMIC_ACQUIRE) ||
      !gStoreRegionBlocks || !blocks || blocks > kXferMax / 4096 ||
      rel >= gStoreRegionBlocks || blocks > gStoreRegionBlocks - rel) return 0;
  const uint64_t lba = gStoreRegionFirst + rel;
  if (lba > 0xffffffffULL - (blocks - 1)) return 0;
  const bool coherent = __atomic_load_n (&opd2404_ufs_coherent_enable, __ATOMIC_ACQUIRE) != 0;
  const uint64_t totalBytes = static_cast<uint64_t> (blocks) * 4096ULL;

  bool pooled;
  const UfsSlot slot = hostSlotTake (&pooled);
  UfsPrd *prd = gPadSlotPrds[slot.index];
  unsigned count = 0;
  if (!padBuildBufferPrds (buffer, offset, totalBytes, !coherent, prd, &count)) {
    hostSlotGive (slot, pooled);
    return 0;
  }

  const uint64_t t0 = mach_absolute_time ();
  if (coherent) {
    if (write) __asm__ volatile ("dsb ishst" ::: "memory");
  } else {
    for (unsigned i = 0; i < count; ++i) {
      if (!padCacheOpPhysical (prd[i].addr, prd[i].bytes, write ? 2U : 0U)) {
        hostSlotGive (slot, pooled);
        return 0;
      }
    }
  }
  gRootDiagnostic.lba = lba;
  __atomic_fetch_add (&gDirectCommands, 1, __ATOMIC_RELAXED);
  uint8_t cdb[10] = { uint8_t (write ? 0x2a : 0x28), 0,
                      uint8_t (lba >> 24), uint8_t (lba >> 16), uint8_t (lba >> 8), uint8_t (lba),
                      0, uint8_t (blocks >> 8), uint8_t (blocks), 0 };
  uint32_t scsi = 0;
  IOReturn status;
  for (unsigned attempt = 0;; ++attempt) {
    status = hostScsiDir (slot, 0, cdb, 10, write ? 1U : 2U, static_cast<uint32_t> (totalBytes),
                          write ? kPadWriteTimeoutUs : kPadReadTimeoutUs, &scsi, prd, count, kUfsExternalCache);
    if (!hostRetryable (status, scsi, attempt)) break;
  }
  if (!write && status == kIOReturnSuccess) {
    if (coherent) {
      __asm__ volatile ("dsb ish" ::: "memory");
    } else {
      for (unsigned i = 0; i < count; ++i) {
        padCacheOpPhysical (prd[i].addr, prd[i].bytes, 1U);
      }
    }
  }
  hostSlotGive (slot, pooled);
  storeAccount (write ? &native_ufs_store_wr_ops : &native_ufs_store_rd_ops,
                write ? &native_ufs_store_wr_ticks : &native_ufs_store_rd_ticks, t0, write ? 'w' : 'r', blocks);
  return status == kIOReturnSuccess ? static_cast<int> (blocks) : -1;
}

// Multi-slot pipelined zero-copy transfer for requests > 256 KiB: splits into 256 KiB chunks
// and issues up to 4 concurrent UFS slots in parallel using non-blocking padSlotTryTake()
// for extra slots (deadlock-free) and per-slot BSS PRD tables (tiny ~200 B stack frame).
static int padDataDirectIo (IOMemoryDescriptor *buffer, uint64_t offset, uint64_t rel, uint64_t totalBlocks, bool write)
{
  if (!gHost.ready || !gZeroCopy || !__atomic_load_n (&opd2404_ufs_zerocopy_enable, __ATOMIC_ACQUIRE) ||
      !gStoreRegionBlocks || !totalBlocks || rel >= gStoreRegionBlocks || totalBlocks > gStoreRegionBlocks - rel) {
    return 0;
  }
  constexpr uint32_t kPipeChunkBlocks = 64;   // 256 KiB per pipelined UFS command
  constexpr unsigned kMaxPipe = 4;            // up to 4 concurrent slots (1 MiB wave)
  if (totalBlocks <= kPipeChunkBlocks) {
    return padDataDirectIoSingle (buffer, offset, rel, static_cast<uint32_t> (totalBlocks), write);
  }
  const bool coherent = __atomic_load_n (&opd2404_ufs_coherent_enable, __ATOMIC_ACQUIRE) != 0;
  unsigned wanted = static_cast<unsigned> ((totalBlocks + kPipeChunkBlocks - 1) / kPipeChunkBlocks);
  if (wanted > kMaxPipe) wanted = kMaxPipe;

  struct PipeCmd {
    unsigned prdCount;
    uint32_t blocks;
    uint64_t lba;
    uint32_t bytes;
    UfsSlot slot;
    bool pooled;
    bool issued;
    uint64_t deadline;
  };
  PipeCmd cmds[kMaxPipe];

  // Acquire slot 0 (blocking) and up to wanted-1 extra slots (non-blocking -> zero deadlock risk).
  // Cap pipelining depth (16 for reads, 12 for writes) so heavy APFS write bursts cannot fill
  // all 32 slots and starve system reads or amplify NAND GC tail latency.
  const uint32_t pipeBusyCap = write ? 12U : 16U;
  cmds[0].slot = hostSlotTake (&cmds[0].pooled);
  cmds[0].issued = false;
  unsigned acquired = 1;
  for (unsigned i = 1; i < wanted; ++i) {
    if (padSlotTryTake (&cmds[i].slot, pipeBusyCap)) {
      cmds[i].pooled = true;
      cmds[i].issued = false;
      ++acquired;
    } else {
      break;
    }
  }

  unsigned active = 0;
  uint64_t curOff = offset;
  uint64_t curRel = rel;
  uint64_t remBlocks = totalBlocks;
  for (unsigned i = 0; i < acquired && remBlocks; ++i) {
    const uint32_t blk = remBlocks > kPipeChunkBlocks ? kPipeChunkBlocks : static_cast<uint32_t> (remBlocks);
    const uint64_t lba = gStoreRegionFirst + curRel;
    if (lba > 0xffffffffULL - (blk - 1)) break;
    const uint32_t bytes = blk * 4096U;
    unsigned prdCount = 0;
    if (!padBuildBufferPrds (buffer, curOff, bytes, !coherent, gPadSlotPrds[cmds[i].slot.index], &prdCount)) break;
    cmds[i].prdCount = prdCount;
    cmds[i].blocks = blk;
    cmds[i].lba = lba;
    cmds[i].bytes = bytes;
    cmds[i].deadline = 0;
    ++active;
    curOff += bytes;
    curRel += blk;
    remBlocks -= blk;
  }
  for (unsigned i = active; i < acquired; ++i) {
    hostSlotGive (cmds[i].slot, cmds[i].pooled);
  }
  if (!active) return 0;

  const uint64_t t0 = mach_absolute_time ();
  uint32_t totalDoneBlocks = 0;
  if (coherent) {
    if (write) __asm__ volatile ("dsb ishst" ::: "memory");
  } else {
    for (unsigned i = 0; i < active; ++i) {
      UfsPrd *prd = gPadSlotPrds[cmds[i].slot.index];
      for (unsigned p = 0; p < cmds[i].prdCount; ++p) {
        if (!padCacheOpPhysical (prd[p].addr, prd[p].bytes, write ? 2U : 0U)) {
          for (unsigned j = 0; j < active; ++j) hostSlotGive (cmds[j].slot, cmds[j].pooled);
          return 0;
        }
      }
    }
  }

  // Phase 1: issue all active slots back-to-back to saturate UFS multi-die parallelism.
  IOReturn overall = kIOReturnSuccess;
  for (unsigned i = 0; i < active; ++i) {
    UfsPrd *prd = gPadSlotPrds[cmds[i].slot.index];
    uint8_t cdb[10] = { uint8_t (write ? 0x2a : 0x28), 0,
                        uint8_t (cmds[i].lba >> 24), uint8_t (cmds[i].lba >> 16),
                        uint8_t (cmds[i].lba >> 8), uint8_t (cmds[i].lba),
                        0, uint8_t (cmds[i].blocks >> 8), uint8_t (cmds[i].blocks), 0 };
    uint32_t scsi = 0;
    IOReturn st = hostScsiIssue (cmds[i].slot, 0, cdb, 10, write ? 1U : 2U, cmds[i].bytes,
                                 write ? kPadWriteTimeoutUs : kPadReadTimeoutUs, &cmds[i].deadline, &scsi,
                                 prd, cmds[i].prdCount, kUfsExternalCache);
    if (st == kIOReturnSuccess) {
      cmds[i].issued = true;
      __atomic_fetch_add (&gDirectCommands, 1, __ATOMIC_RELAXED);
    } else {
      overall = st;
      break;
    }
  }

  // Phase 2: await EVERY issued slot (even on partial failure so no doorbell leaks), retry if BUSY.
  for (unsigned i = 0; i < active; ++i) {
    if (!cmds[i].issued) continue;
    UfsPrd *prd = gPadSlotPrds[cmds[i].slot.index];
    uint32_t scsi = 0;
    IOReturn st = hostScsiAwait (cmds[i].slot, 0, cmds[i].bytes, cmds[i].deadline, &scsi,
                                 kUfsExternalCache, write ? 1U : 2U);
    if (st != kIOReturnSuccess) {
      uint8_t cdb[10] = { uint8_t (write ? 0x2a : 0x28), 0,
                          uint8_t (cmds[i].lba >> 24), uint8_t (cmds[i].lba >> 16),
                          uint8_t (cmds[i].lba >> 8), uint8_t (cmds[i].lba),
                          0, uint8_t (cmds[i].blocks >> 8), uint8_t (cmds[i].blocks), 0 };
      for (unsigned attempt = 0; hostRetryable (st, scsi, attempt); ++attempt) {
        st = hostScsiDir (cmds[i].slot, 0, cdb, 10, write ? 1U : 2U, cmds[i].bytes,
                          write ? kPadWriteTimeoutUs : kPadReadTimeoutUs, &scsi,
                          prd, cmds[i].prdCount, kUfsExternalCache);
      }
    }
    if (st == kIOReturnSuccess) {
      if (!write && !coherent) {
        for (unsigned p = 0; p < cmds[i].prdCount; ++p) {
          padCacheOpPhysical (prd[p].addr, prd[p].bytes, 1U);
        }
      }
      totalDoneBlocks += cmds[i].blocks;
    } else if (overall == kIOReturnSuccess) {
      overall = st;
    }
  }
  if (!write && coherent && overall == kIOReturnSuccess) {
    __asm__ volatile ("dsb ish" ::: "memory");
  }
  for (unsigned i = 0; i < active; ++i) {
    hostSlotGive (cmds[i].slot, cmds[i].pooled);
  }
  if (active > 1) {
    __atomic_fetch_add (&opd2404_ufs_pipe_waves, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add (&opd2404_ufs_pipe_cmds, active, __ATOMIC_RELAXED);
  }
  storeAccount (write ? &native_ufs_store_wr_ops : &native_ufs_store_rd_ops,
                write ? &native_ufs_store_wr_ticks : &native_ufs_store_rd_ticks,
                t0, write ? 'w' : 'r', totalDoneBlocks);
  return overall == kIOReturnSuccess ? static_cast<int> (totalDoneBlocks) : -1;
}

// Read-only hardware IO-coherence proof on SM8650 UFS (stock FDT declares `dma-coherent` on 1d84000.ufshc).
// Reads immutable LUN 0 LBA 1 ("EFI PART") into dirty CPU L1 lines WITHOUT DC CIVAC or DC IVAC across
// 3 distinct fill patterns; enables coherent fast path ONLY if all 3 x 4096 bytes match byte-for-byte.
static void padProbeUfsCoherence (void)
{
  uint8_t *ref = static_cast<uint8_t *> (IOMalloc (4096));
  if (!ref) return;
  if (hostRead4k (0, 1, 1, ref) != kIOReturnSuccess || memcmp (ref, "EFI PART", 8) != 0) {
    IOFree (ref, 4096);
    opd2404_ufs_coherent_probed = -2;
    return;
  }
  IOBufferMemoryDescriptor *dma = IOBufferMemoryDescriptor::inTaskWithOptions (
    kernel_task, static_cast<IOOptionBits> (kIODirectionInOut) | static_cast<IOOptionBits> (kIOMemoryPhysicallyContiguous) |
    static_cast<IOOptionBits> (kIOMemoryMapperNone), 4096, 4096);
  if (!dma) {
    IOFree (ref, 4096);
    opd2404_ufs_coherent_probed = -3;
    return;
  }
  uint8_t *probe = static_cast<uint8_t *> (dma->getBytesNoCopy ());
  IOByteCount segLen = 0;
  const uint64_t phys = dma->getPhysicalSegment (0, &segLen, kIOMemoryMapperNone);
  bool ok = (probe && phys && !(phys & 4095) && segLen >= 4096 && phys < gDmaLimit);
  const uint8_t fills[3] = { 0x5A, 0xA5, 0x3C };
  for (unsigned r = 0; ok && r < 3; ++r) {
    // Dirty every 64-byte cache line in CPU L1 without cleaning to RAM.
    memset (probe, fills[r], 4096);
    __asm__ volatile ("dsb ishst" ::: "memory");
    UfsPrd prd = { phys, 4096U };
    bool pooled = false;
    const UfsSlot slot = hostSlotTake (&pooled);
    uint8_t cdb[10] = { 0x28, 0, 0, 0, 0, 1, 0, 0, 1, 0 };
    uint32_t scsi = 0;
    const IOReturn st = hostScsiDir (slot, 0, cdb, 10, 2U, 4096U, 1000000U, &scsi,
                                     &prd, 1U, kUfsExternalCache);
    hostSlotGive (slot, pooled);
    __asm__ volatile ("dsb ish" ::: "memory");
    if (st != kIOReturnSuccess || memcmp (probe, ref, 4096) != 0) {
      ok = false;
    }
  }
  dma->release ();
  IOFree (ref, 4096);
  opd2404_ufs_coherent_probed = ok ? 1 : -1;
  if (ok) {
    __atomic_store_n (&opd2404_ufs_coherent_enable, 1, __ATOMIC_RELEASE);
  }
}

extern "C" unsigned opd2404_ufs_report (char *out, size_t size)
{
  if (!out || !size) return 0;
  uint32_t slots = 0, peak = 0;
  uint64_t waits = 0;
  native_ufs_slot_stats (&slots, &peak, &waits);
  uint32_t rxGear = 0, txGear = 0, rxLanes = 0, txLanes = 0;
  (void) native_ufs_dme_get (0x1583, 0, &rxGear);
  (void) native_ufs_dme_get (0x1568, 0, &txGear);
  (void) native_ufs_dme_get (0x1580, 0, &rxLanes);
  (void) native_ufs_dme_get (0x1560, 0, &txLanes);
  char stats[512] = {};
  native_ufs_stats_text (stats, sizeof (stats));
  uint64_t maxNs = 0;
  absolutetime_to_nanoseconds (__atomic_load_n (&native_ufs_store_max_ticks, __ATOMIC_RELAXED), &maxNs);
  int n = snprintf (out, size,
                    "OPD2404 UFS: slots=%u(peak=%u,waits=%llu) list=%u zerocopy=%d coherent=%d(probed=%d) "
                    "pipe=%llu/%llu max_ms=%llu link=G%u/%u L%u/%u\n  %s",
                    slots, peak, static_cast<unsigned long long> (waits),
                    static_cast<unsigned> (native_ufs_list_mode),
                    __atomic_load_n (&opd2404_ufs_zerocopy_enable, __ATOMIC_ACQUIRE),
                    __atomic_load_n (&opd2404_ufs_coherent_enable, __ATOMIC_ACQUIRE),
                    __atomic_load_n (&opd2404_ufs_coherent_probed, __ATOMIC_ACQUIRE),
                    static_cast<unsigned long long> (__atomic_load_n (&opd2404_ufs_pipe_waves, __ATOMIC_RELAXED)),
                    static_cast<unsigned long long> (__atomic_load_n (&opd2404_ufs_pipe_cmds, __ATOMIC_RELAXED)),
                    static_cast<unsigned long long> (maxNs / 1000000ULL),
                    rxGear, txGear, rxLanes, txLanes, stats);
  if (n > 0 && static_cast<size_t> (n) < size && __atomic_load_n (&gPadPoisonCaptured, __ATOMIC_ACQUIRE) == 2U) {
    const int extra = snprintf (out + n, size - static_cast<size_t> (n),
                                "\n  poison_snap: rc=%x ocs=%u op=%x lba=%llu proto=%u scsi=%x sense=%x "
                                "is=%x hcs=%x db=%x uic=%x/%x/%x/%x/%x fsr=%x far=%llx",
                                gPadPoisonSnap.result, gPadPoisonSnap.ocs, gPadPoisonSnap.opcode,
                                static_cast<unsigned long long> (gPadPoisonSnap.lba),
                                gPadPoisonSnap.protocol, gPadPoisonSnap.scsi, gPadPoisonSnap.sense,
                                gPadPoisonSnap.interrupt, gPadPoisonSnap.hcs, gPadPoisonSnap.doorbell,
                                gPadPoisonSnap.uic[0], gPadPoisonSnap.uic[1], gPadPoisonSnap.uic[2],
                                gPadPoisonSnap.uic[3], gPadPoisonSnap.uic[4],
                                gPadPoisonSnap.fsr, static_cast<unsigned long long> (gPadPoisonSnap.far));
    if (extra > 0) n += extra;
  }
  return n > 0 ? static_cast<unsigned> (n < static_cast<int> (size) ? n : static_cast<int> (size - 1)) : 0;
}

IOReturn NativeUfsBlock::dataIo (IOMemoryDescriptor *buffer, UInt64 block, UInt64 count,
                                IOStorageCompletion *completion)
{
  constexpr uint32_t sector = 4096;
  if (!buffer || !completion || !completion->action || !count || block >= bytes / sector ||
      count > bytes / sector - block || buffer->getLength () < count * sector) return kIOReturnBadArgument;
  if (!online) return kIOReturnNotReady;
  const IODirection direction = buffer->getDirection ();
  if (direction != kIODirectionIn && direction != kIODirectionOut) return kIOReturnBadArgument;
  const bool write = (direction == kIODirectionOut);

  uint8_t *bounce = nullptr;
  uint64_t done = 0;
  IOReturn status = kIOReturnSuccess;
  while (done < count) {
    const uint64_t remaining = count - done;
    const int direct = padDataDirectIo (buffer, done * sector, block + done, remaining, write);
    if (direct > 0) {
      done += static_cast<uint64_t> (direct);
      continue;
    }
    if (direct < 0) {
      status = kIOReturnIOError;
      break;
    }
    if (!bounce) bounce = takeBounce ();
    const uint32_t blocks = static_cast<uint32_t> (remaining < kDataMax / sector ? remaining : kDataMax / sector);
    const size_t length = blocks * sector;
    const uint64_t offset = done * sector;
    if (write) {
      if (buffer->readBytes (offset, bounce, length) != length ||
          !native_ufs_store_write_cached (block + done, blocks, bounce)) {
        status = kIOReturnIOError;
        break;
      }
    } else if (!native_ufs_store_read (block + done, blocks, bounce) ||
               buffer->writeBytes (offset, bounce, length) != length) {
      status = kIOReturnIOError;
      break;
    }
    done += blocks;
  }
  if (bounce) giveBounce (bounce);
  completion->action (completion->target, completion->parameter, status, done * sector);
  return kIOReturnSuccess;
}

extern "C" bool native_ufs_pad_start_data (IOService *provider)
{
  if (!gStoreGeometry.valid || !gPadBootFirst || gPadBootLast < gPadBootFirst ||
      (gPadBootLast - gPadBootFirst + 1) != kPadBootBlocks ||
      gStoreGeometry.first != gPadBootLast + 1 ||
      (gStoreGeometry.last - gStoreGeometry.first + 1) != kPadRootBlocks ||
      gPadDataFirst != gStoreGeometry.last + 1 || gPadDataLast != kPadDataLast ||
      gPadDataLast < gPadDataFirst || storeMode () != 2 || gStoreRegionBlocks) return false;
  const uint64_t blocks = gPadDataLast - gPadDataFirst + 1;
  if (blocks < kPadMinDataBlocks) return false;

  uint8_t *header = static_cast<uint8_t *> (IOMalloc (4096));
  if (!header) return false;
  const uint64_t apfsBlocks = hostRead4k (0, gPadDataFirst, 1, header) == kIOReturnSuccess &&
                              memcmp (header + 32, "NXSB", 4) == 0 && le32 (header + 36) == 4096
                                ? le64 (header + 40)
                                : 0;
  IOFree (header, 4096);
  if (!apfsBlocks || apfsBlocks > blocks) return false;
  padProbeUfsCoherence ();

  NativeUfsBlock *disk = OSTypeAlloc (NativeUfsBlock);
  if (!disk) return false;
  if (!disk->init (static_cast<OSDictionary *> (nullptr)) ||
      !disk->configure ("OPD2404 Data", gPadDataFirst * 4096, blocks * 4096, true) || !disk->attach (provider)) {
    disk->release ();
    return false;
  }
  if (!hostStoreOpen (gPadDataFirst, blocks)) {
    disk->detach (provider);
    disk->release ();
    return false;
  }
  gStoreRegionFirst = gPadDataFirst;
  gStoreRegionBlocks = blocks;
  if (!disk->start (provider)) {
    gStoreRegionFirst = gStoreRegionBlocks = 0;
    gStoreOpen = false;
    gStoreFirst = gStoreBlocks = 0;
    disk->detach (provider);
    disk->release ();
    return false;
  }
  disk->release ();
  return true;
}

extern "C" int native_ufs_pad_volume (const char *uuid, dev_t *device, char *path, size_t size, uint64_t *bytes)
{
  if (!uuid || strlen (uuid) != 36 || !device || !path || size <= 6 || !bytes || !gStoreRegionBlocks) return 0;
  *device = NODEV;
  path[0] = 0;
  *bytes = 0;
  OSDictionary *matching = IOService::serviceMatching ("IOMedia");
  OSDictionary *properties = OSDictionary::withCapacity (1);
  OSString *wanted = OSString::withCString (uuid);
  const bool ready = matching && properties && wanted && properties->setObject ("UUID", wanted) &&
                     matching->setObject ("IOPropertyMatch", properties);
  OSIterator *iterator = ready ? IOService::getMatchingServices (matching) : nullptr;
  OSSafeReleaseNULL (wanted);
  OSSafeReleaseNULL (properties);
  OSSafeReleaseNULL (matching);
  if (!iterator) return 0;

  IOService *media = OSDynamicCast (IOService, iterator->getNextObject ());
  if (!media || iterator->getNextObject ()) {
    iterator->release ();
    return 0;
  }
  OSString *name = OSDynamicCast (OSString, media->getProperty (kIOBSDNameKey));
  OSNumber *majorNumber = OSDynamicCast (OSNumber, media->getProperty (kIOBSDMajorKey));
  OSNumber *minorNumber = OSDynamicCast (OSNumber, media->getProperty (kIOBSDMinorKey));
  if (name && name->getLength () && name->getLength () < size - 5 && majorNumber && minorNumber &&
      majorNumber->unsigned64BitValue () <= 255 && minorNumber->unsigned64BitValue () <= 0xffffff) {
    unsigned depth = 0;
    for (IOService *node = media; node && depth++ < 64; node = node->getProvider ()) {
      NativeUfsBlock *disk = OSDynamicCast (NativeUfsBlock, node);
      if (!disk) continue;
      if (disk->isDataPartition ()) {
        *device = static_cast<dev_t> (makedev (majorNumber->unsigned32BitValue (), minorNumber->unsigned32BitValue ()));
        snprintf (path, size, "/dev/%s", name->getCStringNoCopy ());
        *bytes = gStoreRegionBlocks * 4096;
      }
      break;
    }
  }
  iterator->release ();
  return *bytes != 0;
}
