// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included by this board's build of ShengUfs, after the unchanged transport.
static constexpr uint64_t kPadBootBlocks = 262144;
static constexpr uint64_t kPadRootBlocks = 4456448;
static constexpr uint64_t kPadMinDataBlocks = 21495808;
static constexpr uint64_t kPadDataLast = 123785983;

// Zero-copy 1 MiB PRD DMA path directly from IOMemoryDescriptor physical segments.
// Returns 1 on success, 0 if the buffer cannot use zero-copy (caller falls back to bounce),
// or -1 on hardware I/O error.
extern "C" vm_offset_t phystokv (uint64_t pa);
extern "C" boolean_t pmap_valid_address (uint64_t physical);
extern "C" volatile int opd2404_ufs_zerocopy_enable = 0;

static bool padCacheOpPhysical (uint64_t pa, uint32_t bytes, bool invalidate)
{
  uint64_t at = pa;
  uint32_t rem = bytes;
  while (rem) {
    const uint32_t pageOff = static_cast<uint32_t> (at & 16383ULL);
    uint32_t chunk = 16384U - pageOff;
    if (chunk > rem) chunk = rem;
    if (!pmap_valid_address (at)) return false;
    const uintptr_t kv = phystokv (at);
    if (!kv) return false;
    if (invalidate) {
      cacheInvalidate (reinterpret_cast<const void *> (kv), chunk);
    } else {
      cacheCivac (reinterpret_cast<const void *> (kv), chunk);
    }
    at += chunk;
    rem -= chunk;
  }
  return true;
}

static int padDataDirectIo (IOMemoryDescriptor *buffer, uint64_t offset, uint64_t rel, uint32_t blocks, bool write)
{
  if (!gHost.ready || !gZeroCopy || !__atomic_load_n (&opd2404_ufs_zerocopy_enable, __ATOMIC_ACQUIRE) ||
      !gStoreRegionBlocks || !blocks || blocks > kXferMax / 4096 ||
      rel >= gStoreRegionBlocks || blocks > gStoreRegionBlocks - rel) return 0;
  const uint64_t lba = gStoreRegionFirst + rel;
  if (lba > 0xffffffffULL - (blocks - 1)) return 0;
  const uint64_t totalBytes = static_cast<uint64_t> (blocks) * 4096ULL;
  UfsPrd prd[kMaxPrds];
  unsigned count = 0;
  for (uint64_t at = 0; at < totalBytes; ) {
    IOByteCount segLen = 0;
    const addr64_t phys = buffer->getPhysicalSegment (offset + at, &segLen, kIOMemoryMapperNone);
    if (!phys || (phys & 4095) || segLen < 4096 || phys >= gDmaLimit) return 0;
    uint64_t avail = totalBytes - at;
    if (segLen < avail) avail = segLen;
    if (gDmaLimit - phys < avail) avail = gDmaLimit - phys;
    avail &= ~4095ULL;
    if (!avail) return 0;
    uint64_t cur = phys;
    uint64_t rem = avail;
    while (rem) {
      const uint32_t piece = static_cast<uint32_t> (rem > kPrdMax ? kPrdMax : rem);
      for (uint32_t off = 0; off < piece; ) {
        const uint32_t pageOff = static_cast<uint32_t> ((cur + off) & 16383ULL);
        uint32_t step = 16384U - pageOff;
        if (step > piece - off) step = piece - off;
        if (!pmap_valid_address (cur + off) || !phystokv (cur + off)) return 0;
        off += step;
      }
      if (count && prd[count - 1].addr + prd[count - 1].bytes == cur &&
          prd[count - 1].bytes + piece <= kPrdMax) {
        prd[count - 1].bytes += piece;
      } else {
        if (count == kMaxPrds) return 0;
        prd[count].addr = cur;
        prd[count].bytes = piece;
        ++count;
      }
      cur += piece;
      rem -= piece;
    }
    at += avail;
  }
  if (!count) return 0;
  const uint64_t t0 = mach_absolute_time ();
  for (unsigned i = 0; i < count; ++i) {
    if (!padCacheOpPhysical (prd[i].addr, prd[i].bytes, false)) return 0;
  }
  bool pooled;
  const UfsSlot slot = hostSlotTake (&pooled);
  gRootDiagnostic.lba = lba;
  __atomic_fetch_add (&gDirectCommands, 1, __ATOMIC_RELAXED);
  uint8_t cdb[10] = { uint8_t (write ? 0x2a : 0x28), 0,
                      uint8_t (lba >> 24), uint8_t (lba >> 16), uint8_t (lba >> 8), uint8_t (lba),
                      0, uint8_t (blocks >> 8), uint8_t (blocks), 0 };
  uint32_t scsi = 0;
  IOReturn status;
  for (unsigned attempt = 0;; ++attempt) {
    status = hostScsiDir (slot, 0, cdb, 10, write ? 1U : 2U, static_cast<uint32_t> (totalBytes),
                          write ? 2000000U : 1000000U, &scsi, prd, count, kUfsExternalCache);
    if (!hostRetryable (status, scsi, attempt)) break;
  }
  if (!write && status == kIOReturnSuccess) {
    for (unsigned i = 0; i < count; ++i) {
      padCacheOpPhysical (prd[i].addr, prd[i].bytes, true);
    }
  }
  hostSlotGive (slot, pooled);
  storeAccount (write ? &native_ufs_store_wr_ops : &native_ufs_store_rd_ops,
                write ? &native_ufs_store_wr_ticks : &native_ufs_store_rd_ticks, t0, write ? 'w' : 'r', blocks);
  return status == kIOReturnSuccess ? 1 : -1;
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
    const uint32_t xferBlocks = static_cast<uint32_t> (remaining < kXferMax / sector ? remaining : kXferMax / sector);
    const int direct = padDataDirectIo (buffer, done * sector, block + done, xferBlocks, write);
    if (direct > 0) {
      done += xferBlocks;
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
