// SPDX-License-Identifier: BSD-2-Clause-Patent
// One CTL0 owns the four firmware VIGs, each fetching a 750-pixel slice.
// Keep GOP's BGRX frame intact. A second frame in the same FDT reservation
// stores BGR without padding per pixel. Both retain eight bits per colour.
static constexpr uint32_t padBase = 0xd5100000, padTail = padBase + 0x1844000;
static constexpr unsigned padWidth = 3000, padHeight = 2120, padPitch = 9024;
static constexpr unsigned padPipeMask = (1u << 18) | 7;
static_assert(padTail - padBase >= 12000 * padHeight &&
              padTail - padBase + padPitch * padHeight <= 0x2b00000, "stock splash bounds");
static constexpr unsigned padChunkRows = 256, padChunks = (padHeight + padChunkRows - 1) / padChunkRows;
static_assert((padPitch * padChunkRows) % 16384 == 0, "native page-aligned scanout pieces");
IOMemoryMap *padDpuMap = nullptr, *padBacking[padChunks] = {};
uintptr_t padChunkBase[padChunks] = {};
IOTimerEventSource *padTimer = nullptr;
volatile uint32_t *padDpu = nullptr;
const OriginalLegacySwapRequest *padPending = nullptr;
const OriginalLegacySwapRequest *padActiveRequest = nullptr;
bool padCommitDirect = false;
unsigned padFrame[2] = {}, padFormat = 0, padPattern = 0;
uint64_t padStart = 0;
uint64_t padLastLatchUs = 0;
bool padTried = false, padQualified = false, padReady = false, padTailShown = false, padLate = false;
bool padCanceled = false;
bool padBlanked = false;
bool padUseSlots = false, padNextTail = false;
bool padSlotUncached[4] = {};
IOMemoryMap *padShownView = nullptr, *padNextView = nullptr;
unsigned padNextStride = 0;
unsigned padLastCounter[2]{};
bool padHaveDirectCounter = false;
enum PadMissStage : unsigned { BeforeFenceQuery, WaitingForFence, PreparingSurface, CleaningToProgram, MissingSample };
const OriginalLegacySwapRequest *padMeasuredSwap = nullptr;
PadMissStage padMissStage = MissingSample;
bool padSawReadyFence = false;
uint64_t padRetryAt = 0;
uint32_t *padHalfRow = nullptr;
struct PadSourceView { IOMemoryDescriptor *descriptor; IOMemoryMap *view; uint64_t lastUse; bool preserveCache; };
PadSourceView padSources[3] = {};
uint64_t padUse = 0;
struct PadPackJob {
    const uint8_t *source;
    uint64_t stride;
    const uintptr_t *chunks;
};
PadPackJob padJob{};
thread_call_t padPackWorker = nullptr;
IOTimerEventSource *padVblankSource = nullptr;
IOTimerEventSource *padTimedTimer = nullptr;
const OriginalLegacySwapRequest *padTimedRequest = nullptr;
IOInterruptEventSource *padFenceSource = nullptr;
IOCommandGate *padFenceGate = nullptr;
bool padInFenceAction = false;
uint64_t padLastNotify = 0, padLastHwNotify = 0;
uint64_t padLastLatchAbs = 0, padLastHwVblankAbs = 0;
pad_timed_present::PeriodEstimator padPeriodEst{};
uint32_t padVblankMisses = 0;

static void padTimedFired(OSObject *owner, IOTimerEventSource *) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    if (!self->padTimedRequest) return;
    self->padTimedRequest = nullptr;
    self->kickSwapQueue();
}

void padCancelTimedPresent() {
    padTimedRequest = nullptr;
    if (padTimedTimer) padTimedTimer->cancelTimeout();
}

void padObserveVblankPeriod(uint64_t edge) {
    if (vsyncInterval) {
        __atomic_store_n(&opd2404_display_pacing[9], vsyncInterval, __ATOMIC_RELAXED);
        if (padPeriodEst.observe(edge, padLastHwVblankAbs, vsyncInterval)) {
            __atomic_store_n(&opd2404_display_pacing[8], padPeriodEst.measured, __ATOMIC_RELAXED);
        }
    }
    padLastHwVblankAbs = edge;
}

bool padPresentNotDue(const OriginalLegacySwapRequest *request) {
    if (!request) return false;
    uint64_t requestedContinuous = 0, acceptedContinuous = 0;
    const auto *bytes = reinterpret_cast<const unsigned char *>(request);
    memcpy(&requestedContinuous, bytes + 1072, sizeof(requestedContinuous));
    memcpy(&acceptedContinuous, bytes + 1080, sizeof(acceptedContinuous));
    if (requestedContinuous)
        __atomic_fetch_add(&opd2404_display_pacing[10], 1ULL, __ATOMIC_RELAXED);
    if (__atomic_load_n(&opd2404_timed_present_mode, __ATOMIC_RELAXED) == 0) {
        if (requestedContinuous)
            __atomic_fetch_add(&opd2404_display_pacing[11], 1ULL, __ATOMIC_RELAXED);
        return false;
    }
    const uint64_t period = padPeriodEst.measured ? padPeriodEst.measured : vsyncInterval;
    if (!requestedContinuous || !period) {
        __atomic_fetch_add(&opd2404_display_pacing[3], 1ULL, __ATOMIC_RELAXED);
        return false;
    }
    const uint64_t nowAbs = mach_absolute_time();
    const uint64_t nowCont = mach_continuous_time();
    const uint64_t asleep = nowCont >= nowAbs ? nowCont - nowAbs : 0;
    const uint64_t acceptedAbs = (acceptedContinuous > asleep) ? (acceptedContinuous - asleep) : 0;
    const pad_timed_present::Clock clk{
        nowAbs,
        nowCont,
        padLastHwVblankAbs,
        period,
        period * 120ULL,
        acceptedAbs,
        padPeriodEst.measured != 0,
    };
    const auto decision = pad_timed_present::decide(requestedContinuous, clk);
    switch (decision) {
    case pad_timed_present::Decision::Due:
        __atomic_fetch_add(&opd2404_display_pacing[3], 1ULL, __ATOMIC_RELAXED);
        return false;
    case pad_timed_present::Decision::OrdinaryUnphased:
        __atomic_fetch_add(&opd2404_display_pacing[6], 1ULL, __ATOMIC_RELAXED);
        return false;
    case pad_timed_present::Decision::LatchupBroken:
        __atomic_fetch_add(&opd2404_display_pacing[7], 1ULL, __ATOMIC_RELAXED);
        return false;
    case pad_timed_present::Decision::Early:
        __atomic_fetch_add(&opd2404_display_pacing[4], 1ULL, __ATOMIC_RELAXED);
        break;
    case pad_timed_present::Decision::NeedsPhase:
        __atomic_fetch_add(&opd2404_display_pacing[5], 1ULL, __ATOMIC_RELAXED);
        break;
    }
    if (!padTimedTimer) {
        if (auto *loop = getWorkLoop()) {
            if (auto *t = IOTimerEventSource::timerEventSource(this, padTimedFired)) {
                if (loop->addEventSource(t) == kIOReturnSuccess) padTimedTimer = t;
                else t->release();
            }
        }
    }
    if (!padTimedTimer) return false;
    padTimedRequest = request;
    uint64_t periodNs = 0;
    absolutetime_to_nanoseconds(period, &periodNs);
    uint64_t waitUs = periodNs > 0 ? (periodNs / 2000ULL) : 4000ULL;
    if (waitUs < 500ULL) waitUs = 500ULL;
    if (waitUs > 16000ULL) waitUs = 16000ULL;
    padTimedTimer->setTimeoutUS(static_cast<UInt32>(waitUs));
    padArmVblank();
    return true;
}

void padNotifyRelbuf(uint32_t swapID) {
    if (!swapID || __atomic_load_n(&opd2404_relbuf_notify_mode, __ATOMIC_RELAXED) == 0) return;
    void *relbufHead = nullptr;
    memcpy(&relbufHead, reinterpret_cast<const unsigned char *>(this) + 0x2098, sizeof(relbufHead));
    if (!relbufHead) {
        __atomic_fetch_add(&opd2404_display_pacing[1], 1ULL, __ATOMIC_RELAXED);
        return;
    }
    const uint64_t shownAt = padLastLatchAbs ? padLastLatchAbs : mach_absolute_time();
    const IOReturn rrc = native_legacy_relbuf_notify(this, swapID, shownAt, shownAt);
    if (rrc == kIOReturnSuccess)
        __atomic_fetch_add(&opd2404_display_pacing[0], 1ULL, __ATOMIC_RELAXED);
    else
        __atomic_fetch_add(&opd2404_display_pacing[2], 1ULL, __ATOMIC_RELAXED);
}

static bool padSwapHistoryRequested() {
    unsigned diagnostic = 0, gpuTrace = 0, exportSeconds = 0;
    PE_parse_boot_argn("diag", &diagnostic, sizeof(diagnostic));
    PE_parse_boot_argn("gpu-trace", &gpuTrace, sizeof(gpuTrace));
    PE_parse_boot_argn("diag-export", &exportSeconds, sizeof(exportSeconds));
    return diagnostic == 1 || gpuTrace == 1 || exportSeconds != 0;
}

void padArmVblank() {
    if (!padVblankSource) return;
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    if (padVblank.source == padVblankSource && !padVblank.failed)
        padSetVblankLocked(!padBlanked && (padPending || padTimedRequest != nullptr || (vsyncTimer && vsyncWanted())));
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
}
static void padVblankFired(OSObject *owner, IOTimerEventSource *sender) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    ++opd2404_vblank_stats[2];
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    const bool valid = padVblank.source == sender && padVblank.active && !padVblank.failed;
    const uint64_t edge = padVblank.absolute, continuous = padVblank.continuous;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    if (!valid) return;
    self->padVblankMisses = 0;
    self->padObserveVblankPeriod(edge);
    self->padLatch();
    if (self->padTimedRequest) {
        self->padTimedRequest = nullptr;
        if (self->padTimedTimer) self->padTimedTimer->cancelTimeout();
        self->kickSwapQueue();
    }
    if (self->vsyncTimer && !self->padBlanked && self->vsyncWanted() &&
        mach_absolute_time() - edge < self->vsyncInterval) self->padLastHwNotify = edge;
    if (edge == self->padLastHwNotify &&
        edge > self->padLastNotify && edge - self->padLastNotify >= self->vsyncInterval * 3 / 4) {
        self->padLastNotify = edge;
        native_legacy_vsync_notify(self, edge, continuous, self->vsyncInterval);
        native_legacy_vsync_observed(1, self->vsyncHz);
        ++opd2404_vblank_stats[3];
    }
    self->padArmVblank();
}
void padInitVblank(IOWorkLoop *loop) {
    unsigned enabled = 0;
    if (!PE_get_default("opd2404-dpu-vblank", &enabled, sizeof(enabled)) || enabled != 1 ||
        opd2404_panel_mode[1] != 120 || !padUseSlots) return;
    opd2404_vblank_stats[0] = 1;
    // Acquire only an idle MDSS summary and an unclaimed INTF1 enable bit.
    if (padRead(0x10) || (padRead(0x1010) & padLeftVblank)) return;
    if (!__atomic_load_n(&padVblank.lock, __ATOMIC_ACQUIRE)) {
        auto *lock = IOSimpleLockAlloc();
        if (!lock) return;
        IOSimpleLock *empty = nullptr;
        if (!__atomic_compare_exchange_n(&padVblank.lock, &empty, lock, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED))
            IOSimpleLockFree(lock);
    }
    auto *source = IOTimerEventSource::timerEventSource(this, &NativeLegacyDisplay::padVblankFired);
    if (!source) return;
    if (loop->addEventSource(source) != kIOReturnSuccess) { source->release(); return; }
    source->enable();
    auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    if (padVblank.source || padVblank.failed) {
        IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
        loop->removeEventSource(source); source->release(); return;
    }
    padVblank.source = padVblankSource = source;
    padVblank.regs = padDpu;
    const bool registered = padVblank.registered;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    uint32_t readback = 0;
    if (!registered) {
        const IOReturn result = armcpu_spi_attach(padDisplayIntid, false, padDisplayIrq, nullptr, &readback, nullptr);
        if (result != kIOReturnSuccess) { padStopVblank(); return; }
        state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
        padVblank.registered = true;
        if ((readback & 7) != 3) padVblank.failed = true;
        IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    }
    state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    const bool usable = !padVblank.failed && (!registered || !armcpu_spi_mask(padDisplayIntid, false));
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    if (!usable) { padStopVblank(); return; }
    if (PAD_DPU_FENCE_GATE) {
        auto *gate = IOCommandGate::commandGate(this, &NativeLegacyDisplay::padRetiredFence);
        if (gate && loop->addEventSource(gate) == kIOReturnSuccess) {
            // IOEventSource keeps a non-owning owner. Pin the registered
            // consumer until stop removes the gate and joins active actions.
            retain();
            state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
            padVblank.fenceLoop = loop;
            padVblank.fenceDisplay = this;
            padVblank.fenceGate = padFenceGate = gate;
            IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
        } else OSSafeReleaseNULL(gate);
    }
    auto *completion = IOInterruptEventSource::interruptEventSource(this, &NativeLegacyDisplay::padFenceReady);
    if (completion) {
        if (loop->addEventSource(completion) == kIOReturnSuccess) {
            if (loop->getThread()) {
                completion->enable();
                state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
                padVblank.fenceSource = padFenceSource = completion;
                IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
            } else loop->removeEventSource(completion);
        }
        if (!padFenceSource) completion->release();
    }
    opd2404_vblank_stats[0] = 2;
    padArmVblank();
}
void padStopVblank() {
    if (!padVblankSource) return;
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    if (padVblank.registered) armcpu_spi_mask(padDisplayIntid, true);
    padSetVblankLocked(false);
    padClearGpuWaitLocked();
    padVblank.fenceSource = nullptr;
    padVblank.fenceGate = nullptr;
    padVblank.fenceLoop = nullptr;
    padVblank.fenceDisplay = nullptr;
    padVblank.source = nullptr;
    padVblank.regs = nullptr;
    padVblank.absolute = padVblank.continuous = 0;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    if (padFenceGate) {
        getWorkLoop()->removeEventSource(padFenceGate);
        OSSafeReleaseNULL(padFenceGate);
        release();
    }
    if (padFenceSource) {
        padFenceSource->disable();
        getWorkLoop()->removeEventSource(padFenceSource);
        OSSafeReleaseNULL(padFenceSource);
    }
    padVblankSource->cancelTimeout();
    getWorkLoop()->removeEventSource(padVblankSource);
    OSSafeReleaseNULL(padVblankSource);
    padLastNotify = padLastHwNotify = 0;
}

static IOReturn padRetiredFence(OSObject *owner, void *value, void *gate, void *, void *) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    const auto flags = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    const bool ready = padVblank.fenceGate == gate && padVblank.nextWait == uintptr_t(value) &&
                       padVblank.snapshotReady && padVblank.fenceOwner == self->fenceFor;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, flags);
    if (!ready) return kIOReturnNotReady;
    self->fenceTimer->cancelTimeout();
    __atomic_fetch_add(&opd2404_fence_gate[0], 1u, __ATOMIC_RELAXED);
    self->fenceTick();
    return kIOReturnSuccess;
}

static void padFenceReady(OSObject *owner, IOInterruptEventSource *sender, int) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    const bool ready = padVblank.fenceSource == sender && padVblank.snapshotReady &&
                       padVblank.fenceOwner == self->fenceFor;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    if (!ready) return;
    // The software event and the bounded timer share the framebuffer gate.
    self->fenceTimer->cancelTimeout();
    self->padInFenceAction = true;
    self->fenceTick();
    self->padInFenceAction = false;
}

void padWaitForGpu(const OriginalLegacySwapRequest *request, bool captured, uint32_t target) {
    if (!padVblankSource) {
        fenceTimer->setTimeoutUS(padReady && !padUseSlots ? 1000 : 200);
        return;
    }
    const unsigned fallbackUs = captured ? 1000 : 200;
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    if (padVblank.fenceOwner == request && padVblank.targetKnown == captured &&
        (!captured || padVblank.fenceTarget == target)) {
        // The timer may have fired while the GPU worker was reading both
        // rings. Let it finish the same wait through a busy polling retry.
        fenceTimer->setTimeoutUS(padVblank.snapshotReady ? 1 : fallbackUs);
        IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
        return;
    }
    // Program the bounded fallback before publishing the target. A GPU
    // completion can then only move the deadline earlier.
    fenceTimer->setTimeoutUS(fallbackUs);
    padVblank.fenceTimer = fenceTimer;
    padVblank.fenceOwner = request;
    padVblank.targetKnown = captured;
    padVblank.fenceTarget = target;
    padVblank.snapshotReady = false;
    ++padVblank.nextWait;
    if (!padVblank.nextWait) ++padVblank.nextWait;
    __atomic_add_fetch(&opd2404_gpu_fence_wakeups[0], 1u, __ATOMIC_RELAXED);
    __atomic_store_n(&padVblank.activeWait, padVblank.nextWait, __ATOMIC_RELEASE);
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
}

void padEndGpuWait() {
    if (!padVblankSource) return;
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    padClearGpuWaitLocked();
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
}

int padQuerySwapFences(const OriginalLegacySwapRequest *request, uint32_t *issued, uint32_t *retired) {
    // The family gate keeps the previous latch and this queue head stable
    // across retries. Only sample the panel when starting a new fence wait.
    if (!fenceSince) {
        padMeasuredSwap = padHaveDirectCounter && padUseSlots && !padBlanked ? request : nullptr;
        padSawReadyFence = false;
        if (padMeasuredSwap) {
            padMissStage = padRead(0x360ac) != padLastCounter[0] || padRead(0x370ac) != padLastCounter[1]
                ? BeforeFenceQuery : CleaningToProgram;
        }
    }
    if (padVblankSource && fenceSince) {
        const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
        const bool ready = padVblank.fenceOwner == request && padVblank.snapshotReady;
        if (ready) {
            *issued = padVblank.issued;
            *retired = padVblank.retired;
            uint64_t ns = 0;
            absolutetime_to_nanoseconds(mach_absolute_time() - padVblank.readyAt, &ns);
            const bool crossed = padRead(0x360ac) != padVblank.readyFrame[0] ||
                                 padRead(0x370ac) != padVblank.readyFrame[1];
            if (padInFenceAction) __atomic_fetch_add(&opd2404_fence_dispatch[0], 1, __ATOMIC_RELAXED);
            __atomic_fetch_add(&opd2404_fence_dispatch[1], ns / 1000, __ATOMIC_RELAXED);
            if (crossed) __atomic_fetch_add(&opd2404_fence_dispatch[2], 1, __ATOMIC_RELAXED);
            __atomic_add_fetch(&opd2404_gpu_fence_snapshots, 1u, __ATOMIC_RELAXED);
            padVblank.snapshotReady = false;
        }
        IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
        if (ready) return 1;
    }
    return opd2404_frame_fences(issued, retired);
}

void padMarkReadyFence(const OriginalLegacySwapRequest *request) {
    if (padMeasuredSwap != request) return;
    padSawReadyFence = true;
    if (padMissStage == CleaningToProgram &&
        (padRead(0x360ac) != padLastCounter[0] || padRead(0x370ac) != padLastCounter[1]))
        padMissStage = WaitingForFence;
}

void padForgetSwapFence(const OriginalLegacySwapRequest *request) {
    if (request && fenceFor == request) {
        padEndGpuWait();
        if (fenceSince && !padPending && !gpuRequest && !latchRequest) transferred = false;
        fenceFor = nullptr;
        fenceSince = 0;
        fenceCaptured = false;
    }
}

IOMemoryMap *padMapSource(IOMemoryDescriptor *descriptor, bool preserveCache) {
    // WindowServer rotates a small set of IOSurfaces. Keep their read-only CPU
    // views while in use. On the direct DPU path use kIOMapDefaultCache
    // (MAP_MEM_NOOP) so write-combined swap surfaces keep their VM_WIMG_WCOMB
    // page attribute instead of being overwritten to VM_WIMG_COPYBACK.
    PadSourceView *oldest = &padSources[0];
    for (auto &entry : padSources) {
        if (entry.descriptor == descriptor && entry.view && entry.preserveCache == preserveCache) {
            entry.lastUse = ++padUse;
            entry.view->retain();
            ++opd2404_source_views[0];
            return entry.view;
        }
        if (entry.lastUse < oldest->lastUse) oldest = &entry;
    }
    OSSafeReleaseNULL(oldest->view);
    oldest->descriptor = nullptr;
    oldest->lastUse = 0;
    oldest->preserveCache = false;
    ++opd2404_source_views[1];
    const IOOptionBits cache = preserveCache ? kIOMapDefaultCache : kIOMapCopybackCache;
    auto *view = descriptor->map(kIOMapAnywhere | kIOMapReadOnly | cache);
    if (view) {
        // IOMemoryMap holds the descriptor. Keep one view reference in this slot.
        view->retain();
        *oldest = {descriptor, view, ++padUse, preserveCache};
    }
    return view;
}

static IOMemoryMap *padMapWindow(uint32_t address, unsigned length, IOOptionBits cache) {
    auto *memory = IODeviceMemory::withRange(address, length);
    auto *map = memory ? memory->map(kIOMapAnywhere | cache) : nullptr;
    OSSafeReleaseNULL(memory);
    return map;
}
static unsigned padPipe(unsigned i) { return 0x5000 + 0x2000 * i; }
bool padReserveTail() {
    if (!primary || !bootMapping || bootMapping->getPhysicalAddress() != padBase ||
        bootMapping->getLength() != 12000 * padHeight) return false;
    for (unsigned i = 0; i < padChunks; ++i) {
        if (padBacking[i]) continue;
        const unsigned row = i * padChunkRows;
        const unsigned count = padHeight - row < padChunkRows ? padHeight - row : padChunkRows;
        padBacking[i] = padMapWindow(padTail + row * padPitch, count * padPitch, kIOMapWriteCombineCache);
        if (!padBacking[i]) { opd2404_flip_stats[0] = 10 + i; return false; }
        padChunkBase[i] = padBacking[i]->getVirtualAddress();
    }
    return true;
}
// IORegistry reads sample the counter and clock on the tablet. No registry
// allocation or serialization occurs while the display workloop latches a swap.
static bool padSerializeScanout(void *, void *, OSSerialize *serializer) {
    static const char *const keys[] = {"NextRefresh", "BeforeProgramOnly", "AfterProgramOnly",
        "BeforeAndAfterProgram", "BeforeFenceQuery", "UntilFenceReady", "SurfaceSetup", "CleanToProgram", "Unobserved"};
    static_assert(sizeof(opd2404_display_cadence) / sizeof(uint32_t) == 2 + sizeof(keys) / sizeof(*keys));
    uint32_t count = 0, cadence[sizeof(keys) / sizeof(*keys)] = {};
    uint64_t ns = 0;
    bool stable = false;
    for (unsigned attempt = 0; attempt < 3 && !stable; ++attempt) {
        const auto start = __atomic_load_n(&padScanoutGeneration, __ATOMIC_ACQUIRE);
        count = __atomic_load_n(&opd2404_direct_latches, __ATOMIC_RELAXED);
        absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
        if (start & 1) continue;
        for (unsigned i = 0; i < sizeof(keys) / sizeof(*keys); ++i)
            cadence[i] = __atomic_load_n(&opd2404_display_cadence[2 + i], __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        stable = __atomic_load_n(&padScanoutGeneration, __ATOMIC_RELAXED) == start;
    }
    auto *sample = OSDictionary::withCapacity(2 + sizeof(keys) / sizeof(*keys));
    if (!sample) return false;
    auto setNumber = [&](const char *key, uint64_t value, unsigned bits) {
        auto *number = OSNumber::withNumber(value, bits);
        if (!number) return false;
        const bool ok = sample->setObject(key, number);
        number->release();
        return ok;
    };
    bool ok = setNumber("DirectLatches", count, 32) && setNumber("UptimeNS", ns, 64);
    for (unsigned i = 0; stable && ok && i < sizeof(keys) / sizeof(*keys); ++i)
        ok = setNumber(keys[i], cadence[i], 32);
    ok = ok && sample->serialize(serializer);
    sample->release();
    return ok;
}
static bool padDisplayBusLive() {
    auto *gcc = padMapWindow(0x00127000, 0x1000, kIOMapInhibitCache);
    if (!gcc) return false;
    const uint32_t ahb = reinterpret_cast<volatile uint32_t *>(gcc->getVirtualAddress())[1];
    gcc->release();
    if (ahb == UINT32_MAX || !(ahb & 1) || ((ahb & (1u << 31)) && !(ahb & 2))) return false;
    auto *power = padMapWindow(0x0af09000, 0x1000, kIOMapInhibitCache);
    if (!power) return false;
    const uint32_t gdsc = reinterpret_cast<volatile uint32_t *>(power->getVirtualAddress())[1];
    power->release();
    return gdsc != UINT32_MAX && (gdsc & (3u << 15)) == (1u << 16);
}
uint32_t padRead(unsigned offset) const { return padDpu[offset / 4]; }
void padWrite(unsigned offset, uint32_t value) { padDpu[offset / 4] = value; }
bool padQualify() {
    if (padTried) return padQualified;
    if (!primary || !bootMapping || bootMapping->getPhysicalAddress() != padBase ||
        bootMapping->getLength() < 12000 * padHeight) return false;
    opd2404_flip_stats[0] = 1;
    if (!padDisplayBusLive()) return false;
    padDpuMap = padMapWindow(0x0ae00000, 0x38000, kIOMapInhibitCache);
    if (!padDpuMap) return false;
    padTried = true;
    padDpu = reinterpret_cast<volatile uint32_t *>(padDpuMap->getVirtualAddress());
    if (padRead(0) != 0xa0000000 || padRead(0x160f4) != 6 ||
        padRead(0x160fc) != 0xf0000 || padRead(0x160e8) != 15 ||
        padRead(0x36000) != 1 || padRead(0x37000) != 1 || padRead(0x16018)) return false;
    opd2404_flip_stats[0] = 2;
    padFormat = padRead(padPipe(0) + 0x30);
    padPattern = padRead(padPipe(0) + 0x34);
    const unsigned rgbOrder = padPattern & 0xffffff;
    if (padFormat != 0x237ff || (rgbOrder != 0x020001 && rgbOrder != 0x010002)) return false;
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned p = padPipe(i);
        if (padRead(p) != 0x084802ee || padRead(p + 8) != i * 750 ||
            padRead(p + 0x14) != padBase || padRead(p + 0x24) != 12000 ||
            padRead(p + 0x30) != padFormat || padRead(p + 0x34) != padPattern) return false;
    }
    opd2404_flip_stats[0] = 3;
    padQualified = true;
    return true;
}
// The stock CSOT 60/120 Hz pair has identical clocks, active pixels, panel
// commands, and horizontal timing. Only VFP changes (2382 to 26 lines).
// The observed inherited fetch start is in the first two lines after active
// video and fits both modes. Both DSI hosts and both INTFs must agree.
static constexpr unsigned padHTotal = 738, padSlowLines = 4712, padFastLines = 2356;

void padSetPeriods(volatile uint32_t *host[2], unsigned lines) {
    for (unsigned i = 0; i < 2; ++i) {
        host[i][0x1e8 / 4] = 1;  // Double-buffer the host timing.
        __asm__ volatile("dsb sy" ::: "memory");
        host[i][0x2c / 4] = ((lines - 1) << 16) | (padHTotal - 1);
        host[i][0x1e4 / 4] = 1;
        padWrite(0x3600c + 0x1000 * i, lines * padHTotal);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    padWrite(0x16110, 6);  // CTL0 drives INTF1 and INTF2.
    __asm__ volatile("dsb sy" ::: "memory");
    padWrite(0x16018, 1u << 31);
    __asm__ volatile("dsb sy" ::: "memory");
}

void padSelectRefresh() {
    unsigned requested = 0;
    if (!primary || !bootMapping || !PE_get_default("opd2404-panel-120hz", &requested, sizeof(requested)) || requested != 1 ||
        opd2404_panel_mode[0]) return;
    opd2404_panel_mode[0] = 1;
    if (!padQualify()) return;
    opd2404_panel_mode[0] = 2;
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned base = 0x36000 + 0x1000 * i;
        if (padRead(base + 8) != 0x02e20014 || padRead(base + 0xc) != padSlowLines * padHTotal ||
            padRead(base + 0x1c) != 154980 || padRead(base + 0x24) != 1719539 ||
            padRead(base + 4) != 0x80800000 || padRead(base + 0x170) != 1720279) return;
    }
    IOMemoryMap *maps[] = {padMapWindow(0x0ae94000, 0x1000, kIOMapInhibitCache),
                           padMapWindow(0x0ae96000, 0x1000, kIOMapInhibitCache)};
    volatile uint32_t *host[2] = {};
    uint32_t savedDb[2] = {};
    bool match = true;
    for (unsigned i = 0; i < 2; ++i) {
        if (!maps[i]) { match = false; continue; }
        host[i] = reinterpret_cast<volatile uint32_t *>(maps[i]->getVirtualAddress());
        savedDb[i] = host[i][0x1e8 / 4];
        if ((host[i][1] & 3) != 3 || host[i][0x2c / 4] != 0x126702e1 || savedDb[i] > 1) match = false;
    }
    if (match) {
        opd2404_panel_mode[0] = 3;
        padSetPeriods(host, padFastLines);
        IOSleep(40);
        const uint32_t first[] = {padRead(0x360ac), padRead(0x370ac)};
        const uint64_t start = mach_absolute_time();
        IOSleep(120);
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(mach_absolute_time() - start, &ns);
        bool fast = ns && !(padRead(0x16018) & (1u << 31));
        for (unsigned i = 0; i < 2; ++i) {
            uint32_t frames = padRead(0x360ac + 0x1000 * i) - first[i];
            unsigned hz = ns ? static_cast<unsigned>((frames * 1000000000ull + ns / 2) / ns) : 0;
            opd2404_panel_mode[2 + i] = hz;
            if (hz < 108 || hz > 132 || host[i][0x2c / 4] != 0x093302e1 ||
                padRead(0x3600c + 0x1000 * i) != padFastLines * padHTotal) fast = false;
        }
        if (fast) {
            __atomic_store_n(&opd2404_panel_mode[1], 120u, __ATOMIC_RELEASE);
            opd2404_panel_mode[0] = 4;
        } else {
            padSetPeriods(host, padSlowLines);
            IOSleep(40);
            opd2404_panel_mode[0] = 5;
        }
        for (unsigned i = 0; i < 2; ++i) host[i][0x1e8 / 4] = savedDb[i];
        __asm__ volatile("dsb sy" ::: "memory");
    }
    for (auto &map : maps) OSSafeReleaseNULL(map);
}
bool padInitialize() {
    if (padReady) return true;
    if (!padQualify()) return false;
    const uint64_t now = nowUs();
    if (now < padRetryAt) return false;
    padRetryAt = now + 500000;
    if (!padReserveTail()) return false;
    opd2404_flip_stats[0] = 20;
    auto *loop = getWorkLoop();
    padTimer = loop ? IOTimerEventSource::timerEventSource(this, &NativeLegacyDisplay::padPoll) : nullptr;
    if (!padTimer) return false;
    opd2404_flip_stats[0] = 21;
    if (loop->addEventSource(padTimer) != kIOReturnSuccess) {
        OSSafeReleaseNULL(padTimer);
        return false;
    }
    if (!fenceTimer) {
        fenceTimer = IOTimerEventSource::timerEventSource(this, &NativeLegacyDisplay::fenceFired);
        if (!fenceTimer || loop->addEventSource(fenceTimer) != kIOReturnSuccess) {
            OSSafeReleaseNULL(fenceTimer);
            loop->removeEventSource(padTimer);
            OSSafeReleaseNULL(padTimer);
            return false;
        }
    }
    padPackWorker = thread_call_allocate_with_priority(padFrameWorker, &padJob, THREAD_CALL_PRIORITY_USER);
    unsigned mode = 0;
    if (PE_get_default("opd2404-dpu-scanout", &mode, sizeof(mode)) && mode == 2 &&
        &native_ufs_dpu_map && &native_ufs_dpu_state && native_ufs_dpu_state == 0x80000004) {
        directPages = static_cast<uint64_t *>(IOMallocData(8192 * sizeof(uint64_t)));
        padUseSlots = directPages != nullptr;
    }
    padReady = true;
    unsigned cpuPresent = 0;
    padCommitDirect = PAD_DPU_COMMIT_ACTIVE &&
                      PE_parse_boot_argn("offline-legacy-cpu-present", &cpuPresent, sizeof(cpuPresent)) &&
                      cpuPresent == 1;
    padInitVblank(loop);
    auto *stats = OSSerializer::forTarget(nullptr, padSerializeScanout);
    if (stats) {
        setProperty("CaihongScanout", stats);
        stats->release();
    }
#if PAD_DPU_COMMIT_ACTIVE
    if (padCommitDirect) {
        OSSharedPtr<OSSerializer> queue(OSSerializer::forTarget(nullptr, padSerializeSwapQueue), OSNoRetain);
        if (queue) setProperty("CaihongSwapQueue", queue.get());
        OSSharedPtr<OSSerializer> clean(OSSerializer::forTarget(nullptr, padSerializeClean), OSNoRetain);
        if (clean) setProperty("CaihongScanoutClean", clean.get());
    }
#endif
    opd2404_flip_stats[0] = 4;
    return true;
}
static void padPackRow(uint8_t *dest, const uint32_t *source) {
    // Eight little-endian BGRX pixels fill three 64-bit WC stores. The
    // secondary base and each row are 8-byte aligned. Never read the scanout.
    static_assert(padWidth % 8 == 0 && padPitch % 8 == 0 && padTail % 8 == 0, "packed scanout alignment");
    auto *out = reinterpret_cast<uint64_t *>(dest);
    constexpr uint64_t rgb = 0x00ffffff;
    for (unsigned x = 0; x < padWidth; x += 8) {
        const uint64_t a = source[x], b = source[x + 1], c = source[x + 2], d = source[x + 3];
        const uint64_t e = source[x + 4], f = source[x + 5], g = source[x + 6], h = source[x + 7];
        *out++ = (a & rgb) | ((b & rgb) << 24) | (c << 48);
        *out++ = ((c & rgb) >> 16) | ((d & rgb) << 8) | ((e & rgb) << 32) | (f << 56);
        *out++ = ((f & rgb) >> 8) | ((g & rgb) << 16) | (h << 40);
    }
}
static void padPackRows(const PadPackJob &job, unsigned first, unsigned end) {
    for (unsigned y = first; y < end; ++y) {
        const auto *row = reinterpret_cast<const uint32_t *>(job.source + job.stride * y);
        auto *base = reinterpret_cast<uint8_t *>(job.chunks[y / padChunkRows]);
        padPackRow(base + (y % padChunkRows) * padPitch, row);
    }
}
static constexpr unsigned padSplitRow = (padChunks / 2) * padChunkRows;
struct PadScanoutCleanRange {
    uintptr_t address;
    unsigned bytes, next, workerChunks;
    bool shared;
};
// Each 2 MiB boundary is a native-page boundary. The first and final ranges
// are clipped to the retained mapping. Both participants finish their clean
// to PoC before this workloop allows the DPU to read the frame.
static unsigned padDrainScanoutRanges(PadScanoutCleanRange &job) {
    constexpr uintptr_t grain = 2u << 20;
    constexpr uintptr_t pageMask = 16383;
    const uintptr_t base = job.address & ~pageMask;
    const uintptr_t end = job.address + job.bytes;
    unsigned completed = 0;
    for (;;) {
        const unsigned index = __atomic_fetch_add(&job.next, 1u, __ATOMIC_RELAXED);
        const uintptr_t start = index ? base + index * grain : job.address;
        if (start >= end) return completed;
        const uintptr_t limit = base + (index + 1) * grain;
        opd2404_clean_scanout(start, static_cast<unsigned>((limit < end ? limit : end) - start));
        ++completed;
    }
}
#if PAD_DPU_COMMIT_ACTIVE
static bool padSerializeClean(void *, void *, OSSerialize *serializer) {
    const auto get = [](uint64_t *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); };
    const struct { const char *name; uint64_t value; } fields[] = {
        {"FixedFrames", get(&opd2404_clean_frames[0])}, {"FixedNS", get(&opd2404_clean_ns[0])},
        {"SharedFrames", get(&opd2404_clean_frames[1])}, {"SharedNS", get(&opd2404_clean_ns[1])},
        {"WorkerChunks", get(&opd2404_clean_worker_chunks)}, {"TotalChunks", get(&opd2404_clean_total_chunks)},
        {"SkippedGpuFrames", get(&opd2404_clean_skipped_gpu)},
        {"SkippedUncachedFrames", get(&opd2404_clean_skipped_uncached)},
        {"LastDirectAttr", get(&opd2404_direct_page_attr)}
    };
    OSSharedPtr<OSDictionary> data(OSDictionary::withCapacity(9), OSNoRetain);
    if (!data) return false;
    for (const auto &field : fields) {
        OSSharedPtr<OSNumber> n(OSNumber::withNumber(field.value, 64), OSNoRetain);
        if (!n || !data->setObject(field.name, n.get())) return false;
    }
    return data->serialize(serializer);
}
#endif
static void padFrameWorker(thread_call_param_t context, thread_call_param_t directRange) {
    if (directRange) {
        auto &tail = *static_cast<PadScanoutCleanRange *>(directRange);
        if (tail.shared) tail.workerChunks = padDrainScanoutRanges(tail);
        else opd2404_clean_scanout(tail.address, tail.bytes);
        return;
    }
    const auto &job = *static_cast<const PadPackJob *>(context);
    padPackRows(job, padSplitRow, padHeight);
    // Complete this CPU's write-combined stores before the workloop latches the frame.
    __asm__ volatile("dsb st" ::: "memory");
}
void padCleanDirectScanout(const OriginalLegacySwapRequest *request, int slot, uint64_t physical, uintptr_t address, unsigned bytes) {
    const unsigned before[] = {padRead(0x360ac), padRead(0x370ac)};
    if (request == padMeasuredSwap && padSawReadyFence && padMissStage == CleaningToProgram &&
        (before[0] != padLastCounter[0] || before[1] != padLastCounter[1]))
        padMissStage = PreparingSurface;
#if PAD_DPU_COMMIT_ACTIVE
    if (__atomic_load_n(&opd2404_dpu_skip_gpu_clean, __ATOMIC_RELAXED)) {
        const bool uncached = slot >= 0 && unsigned(slot) < sizeof(padSlotUncached) / sizeof(padSlotUncached[0]) && padSlotUncached[slot];
        if (uncached || (&opd2404_consume_gpu_cleaned_import && opd2404_consume_gpu_cleaned_import(physical, bytes))) {
            __asm__ volatile("dsb sy" ::: "memory");
            __atomic_fetch_add(uncached ? &opd2404_clean_skipped_uncached : &opd2404_clean_skipped_gpu, uint64_t(1), __ATOMIC_RELAXED);
            if (padRead(0x360ac) != before[0] || padRead(0x370ac) != before[1])
                __atomic_fetch_add(&opd2404_scanout_clean_frames[2], 1u, __ATOMIC_RELAXED);
            return;
        }
    }
#else
    (void)slot; (void)physical;
#endif
    // The validated pitched BGRA view stays retained until both ranges reach
    // PoC. Split at a native page boundary so no cache line has two owners.
    const uintptr_t midpoint = (address + bytes / 2) & ~uintptr_t(16383);
    bool onWorker = false;
#if PAD_DPU_COMMIT_ACTIVE
    const uint64_t start = mach_absolute_time();
    const bool shared = padPackWorker && __atomic_load_n(&opd2404_dpu_shared_clean, __ATOMIC_RELAXED);
    if (shared) {
        PadScanoutCleanRange job{address, bytes, 0, 0, true};
        thread_call_enter1(padPackWorker, &job);
        const unsigned local = padDrainScanoutRanges(job);
        thread_call_cancel_wait(padPackWorker);
        onWorker = job.workerChunks != 0;
        __atomic_fetch_add(&opd2404_clean_worker_chunks, uint64_t(job.workerChunks), __ATOMIC_RELAXED);
        __atomic_fetch_add(&opd2404_clean_total_chunks, uint64_t(job.workerChunks + local), __ATOMIC_RELAXED);
    } else
#endif
    if (padPackWorker && midpoint > address && midpoint - address < bytes) {
        const unsigned first = static_cast<unsigned>(midpoint - address);
        PadScanoutCleanRange tail{midpoint, bytes - first, 0, 0, false};
        thread_call_enter1(padPackWorker, &tail);
        opd2404_clean_scanout(address, first);
        // The pack and direct paths run under the same gate. A canceled tail
        // is ours to finish. Otherwise the worker has completed its barrier.
        if (thread_call_cancel_wait(padPackWorker))
            opd2404_clean_scanout(tail.address, tail.bytes);
        else onWorker = true;
    } else opd2404_clean_scanout(address, bytes);
#if PAD_DPU_COMMIT_ACTIVE
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time() - start, &ns);
    __atomic_fetch_add(&opd2404_clean_ns[shared], ns, __ATOMIC_RELAXED);
    __atomic_fetch_add(&opd2404_clean_frames[shared], uint64_t(1), __ATOMIC_RELAXED);
#endif
    __atomic_fetch_add(&opd2404_scanout_clean_frames[onWorker ? 0 : 1], 1u, __ATOMIC_RELAXED);
    if (padRead(0x360ac) != before[0] || padRead(0x370ac) != before[1])
        __atomic_fetch_add(&opd2404_scanout_clean_frames[2], 1u, __ATOMIC_RELAXED);
}
void padPackFrame(const uint8_t *source, uint64_t stride) {
    padJob = {source, stride, padChunkBase};
    if (padPackWorker) thread_call_enter(padPackWorker);
    padPackRows(padJob, 0, padSplitRow);
    // Cancel a still-queued job and finish inline. For a running job this
    // waits for its stores before either the source mapping or job goes away.
    if (!padPackWorker || thread_call_cancel_wait(padPackWorker)) {
        padPackRows(padJob, padSplitRow, padHeight);
        __atomic_fetch_add(&opd2404_pack_workers[1], 1u, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&opd2404_pack_workers[0], 1u, __ATOMIC_RELAXED);
    }
    padJob = {};
}
bool padDraw(const uint8_t *source, uint64_t stride, uint64_t length, bool half) {
    if (padBlanked) return true;  // Both hardware targets were cleared on display sleep.
    const bool packed = !padTailShown;
    auto *boot = reinterpret_cast<uint8_t *>(bootMapping->getVirtualAddress());
    const unsigned pitch = packed ? padPitch : 12000;
    if (!source) {
        if (packed) {
            for (unsigned i = 0; i < padChunks; ++i)
                bzero(reinterpret_cast<void *>(padChunkBase[i]), padBacking[i]->getLength());
        } else return native_legacy_fill_pixels(boot, pitch * padHeight, pitch, padWidth, padHeight, 0xff000000u);
        return true;
    }
    const unsigned rowBytes = padWidth * (half ? 8 : 4);
    if (length < rowBytes || stride < rowBytes || stride > (length - rowBytes) / (padHeight - 1) ||
        (reinterpret_cast<uintptr_t>(source) & 3) || (stride & 3)) return false;
    if (!packed && !half && stride == pitch) { memcpy(boot, source, pitch * padHeight); return true; }
    if (packed && !half) { padPackFrame(source, stride); return true; }
    if (packed && half && !padHalfRow)
        padHalfRow = static_cast<uint32_t *>(IOMallocData(12000));
    if (packed && half && !padHalfRow) return false;
    for (unsigned y = 0; y < padHeight; ++y) {
        const auto *row = source + stride * y;
        auto *out = packed ? reinterpret_cast<uint8_t *>(padChunkBase[y / padChunkRows]) + (y % padChunkRows) * pitch :
                             boot + pitch * y;
        if (half) {
            auto *converted = packed ? padHalfRow : reinterpret_cast<uint32_t *>(out);
            if (!convertHalfRows(converted, 12000, 12000, row, rowBytes, rowBytes, padWidth, 1)) return false;
            if (packed) padPackRow(out, converted);
        } else memcpy(out, row, 12000);
    }
    return true;
}
bool padBlankForSleep() {
    if (!padInitialize()) return false;
    if (padBlanked) return true;
    // Both targets remain owned by this display. A previously scheduled latch
    // can still occur while macOS finishes the sleep transition.
    for (unsigned i = 0; i < padChunks; ++i)
        bzero(reinterpret_cast<void *>(padChunkBase[i]), padBacking[i]->getLength());
    auto *boot = reinterpret_cast<uint8_t *>(bootMapping->getVirtualAddress());
    if (!native_legacy_fill_pixels(boot, 12000 * padHeight, 12000, padWidth, padHeight, 0xff000000u))
        return false;
    __asm__ volatile("dsb sy" ::: "memory");
    if (shownSlot >= 0 || pendingSlot >= 0) {
        // A power request can arrive between a direct submit and its latch.
        // The replacement is the cleared firmware frame. Keep both surface
        // references until the four pipes have latched the replacement.
        padProgram(false);
        if (!padWaitBootLatch()) return false;
        pendingSlot = shownSlot = -1;
        padNextTail = padTailShown = false;
        OSSafeReleaseNULL(padShownView);
        OSSafeReleaseNULL(padNextView);
        opd2404_scanout_latched(nullptr, 0, 0);
    }
    padBlanked = true;
    padArmVblank();
    return true;
}
void padProgram(bool tail, uint32_t directAddress = 0, unsigned directStride = 0) {
    const unsigned address = directAddress ? directAddress : (tail ? padTail : padBase);
    for (unsigned i = 0; i < 4; ++i) {
        unsigned p = padPipe(i);
        padWrite(p + 0x14, address);
        padWrite(p + 0x24, directAddress ? directStride : (tail ? padPitch : 12000));
        // sde_hw_sspp_setup_format, interleaved RGB888: tight, three 8-bit components.
        padWrite(p + 0x30, tail ? 0x2243f : padFormat);
        padWrite(p + 0x34, tail ? (padPattern & 0xffffff) : padPattern);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    padWrite(0x16018, padPipeMask);
    __asm__ volatile("dsb sy" ::: "memory");
}
bool padWaitBootLatch() {
    uint32_t frame[2] = {padRead(0x360ac), padRead(0x370ac)};
    for (unsigned i = 0; i < 60; ++i) {
        if (!(padRead(0x16018) & padPipeMask) && padRead(0x360ac) != frame[0] &&
            padRead(0x370ac) != frame[1]) return true;
        IOSleep(1);
    }
    return false;
}
const OriginalLegacySwapRequest *padFamilyCurrent() const {
    const OriginalLegacySwapRequest *current = nullptr;
    memcpy(&current, reinterpret_cast<const uint8_t *>(this) + kLegacyCurrentSwap, sizeof(current));
    return current;
}
void padSubmit(const OriginalLegacySwapRequest *request, int slot = -1, unsigned stride = 0) {
    if (slot >= 0 && padLastLatchUs) {
        for (unsigned i = 0; i < sizeof(validated) / sizeof(validated[0]); ++i) {
            if (validated[i] != request || !validatedAt[i]) continue;
            const uint64_t accepted = validatedAt[i];
            ++opd2404_swap_queue[0];
            if (accepted <= padLastLatchUs) ++opd2404_swap_queue[1];
            else opd2404_swap_queue[2] += accepted - padLastLatchUs;
            opd2404_swap_queue[3] += nowUs() - accepted;
            const unsigned depth = validatedCount();
            if (depth > opd2404_swap_queue[4]) opd2404_swap_queue[4] = depth;
            break;
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
    padStart = mach_absolute_time();
    padPending = request;
    padCanceled = false;
    transferred = true;
    shadowValid = false;
    padLate = false;
    pendingSlot = slot;
    padNextTail = slot < 0 && !padTailShown;
    padNextStride = stride;
    // The flush can take effect at the boundary immediately following its
    // write. Snapshot both links first so that boundary is observable.
    for (unsigned i = 0; i < 2; ++i) padFrame[i] = padRead(0x360ac + i * 0x1000);
    padProgram(padNextTail, slot >= 0 ? directSlots[slot].iova : 0, stride);
    // Move the committed buffer to the family's in-flight slot under the
    // framebuffer gate. The next request can occupy its real queue head
    // while this buffer waits for the two hardware links to latch.
    // A change of policy applies only to a new submission. padLatch still
    // finishes an already activated request according to its recorded owner.
    if (slot >= 0 && padCommitDirect && padOverlapEnabled() && activateOnlyPendingSwap(request)) {
        padActiveRequest = request;
        __atomic_fetch_add(&opd2404_committed_swaps[0], 1, __ATOMIC_RELAXED);
    }
    padArmVblank();
    ++opd2404_flip_stats[1];
    // Allow the hardware event to take the gate first. Keep a bounded timer
    // for missing interrupts, then use the ordinary scanline timer after two
    // consecutive misses. A delivered interrupt restores interrupt timing.
    const bool irqTiming = padVblankSource && padVblankMisses < 2;
    padTimer->setTimeoutUS(irqTiming ? 10000 : 200);
}
static void padPoll(OSObject *owner, IOTimerEventSource *) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    if (self->padPending && self->padVblankSource && self->padVblankMisses < 2)
        ++self->padVblankMisses;
    self->padLatch();
}
void padLatch() {
    if (!padPending) return;
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time() - padStart, &ns);
    const unsigned frame[] = {padRead(0x360ac), padRead(0x370ac)};
    if ((padRead(0x16018) & padPipeMask) || frame[0] == padFrame[0] || frame[1] == padFrame[1]) {
        if (ns > 50000000 && !padLate) { ++opd2404_flip_stats[3]; padLate = true; }
        unsigned retryUs = padLate ? 16000 : 200;
        if (!padLate && frame[0] == padFrame[0] && frame[1] == padFrame[1] &&
            opd2404_panel_mode[1] == 120) {
            // Both INTFs scan the stock 2356-line mode. Sleep through the
            // middle of a scan instead of waking the IOKit loop every 200 us.
            const unsigned left = padRead(0x360b0) & 0xffff;
            const unsigned right = padRead(0x370b0) & 0xffff;
            const unsigned later = left > right ? left : right;
            if (left && right && later < padFastLines &&
                later - (left < right ? left : right) <= 16) {
                const unsigned untilUs = (padFastLines - later) * 8333 / padFastLines;
                if (untilUs > 1000) retryUs = untilUs > 4000 ? 3200 : untilUs - 800;
            }
        }
        padTimer->setTimeoutUS(retryUs);
        return;
    }
    padTailShown = padNextTail;
    shownSlot = pendingSlot;
    pendingSlot = -1;
    OSSafeReleaseNULL(padShownView);
    padShownView = padNextView;
    padNextView = nullptr;
    opd2404_scanout_latched(padTailShown ? padChunkBase : nullptr, padShownView ? padNextStride : padPitch,
                            padShownView ? padShownView->getVirtualAddress() : 0);
    if (shownSlot >= 0) {
        const auto latches = __atomic_load_n(&opd2404_direct_latches, __ATOMIC_RELAXED) + 1u;
        if ((latches & 63) == 1) {
            // Stock qcom,sde-off is 0x1000. Preserve all firmware interrupt
            // masks and sticky status while observing the two active INTFs.
            opd2404_dpu_interrupts[0] = padRead(0x1010);
            opd2404_dpu_interrupts[1] = padRead(0x1014);
            opd2404_dpu_interrupts[2] = padRead(0x1008);
            for (unsigned i = 0; i < 2; ++i) {
                const unsigned pixels = padRead(0x36268 + i * 0x1000);
                if (pixels > opd2404_dpu_interrupts[3 + i]) opd2404_dpu_interrupts[3 + i] = pixels;
            }
        }
        __atomic_fetch_add(&opd2404_present_us[0], opd2404_source_views[3], __ATOMIC_RELAXED);
        __atomic_fetch_add(&opd2404_present_us[1], ns / 1000, __ATOMIC_RELAXED);
    }
    const bool count = shownSlot >= 0 && !padBlanked && opd2404_panel_mode[1] == 120;
    // Keep the registry snapshot coherent without acquiring the framebuffer
    // gate in a property callback. No register I/O happens inside this update.
    const uint32_t generation = __atomic_load_n(&padScanoutGeneration, __ATOMIC_RELAXED);
    if (shownSlot >= 0) {
        __atomic_store_n(&padScanoutGeneration, generation + 1, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        __atomic_fetch_add(&opd2404_direct_latches, 1u, __ATOMIC_RELAXED);
    }
    if (count) {
        auto record = [](unsigned i) {
            auto *counter = &opd2404_display_cadence[i];
            __atomic_store_n(counter, __atomic_load_n(counter, __ATOMIC_RELAXED) + 1u, __ATOMIC_RELAXED);
        };
        const bool consecutive = padHaveDirectCounter && frame[0] - padLastCounter[0] == 1 &&
                                 frame[1] - padLastCounter[1] == 1;
        auto &streak = opd2404_display_cadence[0];
        streak = consecutive ? streak + 1 : 1;
        if (streak > opd2404_display_cadence[1]) opd2404_display_cadence[1] = streak;
        if (consecutive) record(2);
        else if (padHaveDirectCounter) {
            // padFrame is the register snapshot just before programming both
            // links. The second interval includes programming and IRQ service.
            const bool before = padFrame[0] != padLastCounter[0] || padFrame[1] != padLastCounter[1];
            const bool after = frame[0] - padFrame[0] > 1 || frame[1] - padFrame[1] > 1;
            if (before) {
                const auto stage = padMeasuredSwap == padPending && padSawReadyFence ? padMissStage : MissingSample;
                record(6 + stage);
            }
            if (before && after) record(5);
            else if (before) record(3);
            else if (after) record(4);
        }
        padLastCounter[0] = frame[0]; padLastCounter[1] = frame[1];
    }
    if (shownSlot >= 0) __atomic_store_n(&padScanoutGeneration, generation + 2u, __ATOMIC_RELEASE);
    padHaveDirectCounter = count;
    padMeasuredSwap = nullptr;
    ++opd2404_flip_stats[2];
    padLastLatchUs = nowUs();
    padLastLatchAbs = mach_absolute_time();
    opd2404_flip_stats[4] = static_cast<uint32_t>(ns / 1000);
    auto *request = padPending;
    padPending = nullptr;
    if (padActiveRequest == request && padFamilyCurrent() == request) {
        if (pendingSwapRequest())
            __atomic_fetch_add(&opd2404_committed_swaps[1], 1, __ATOMIC_RELAXED);
    } else if (padActiveRequest || padCanceled || !isValidated(request) || pendingSwapRequest() != request) {
        if (padActiveRequest)
            __atomic_fetch_add(&opd2404_committed_swaps[2], 1, __ATOMIC_RELAXED);
        padActiveRequest = nullptr;
        transferred = false;
        kickSwapQueue();
        return;
    }
    native_legacy_transfer_observed(kIOReturnSuccess, request, 12000 * padHeight);
    finishTransfer(request);
}
void padStop() {
    padStopVblank();
    padCancelTimedPresent();
    if (padTimedTimer) {
        if (auto *loop = getWorkLoop()) loop->removeEventSource(padTimedTimer);
        OSSafeReleaseNULL(padTimedTimer);
    }
    if (padTimer) {
        padTimer->cancelTimeout();
        if (padReady) getWorkLoop()->removeEventSource(padTimer);
    }
    if (padReady && (padPending || padTailShown || shownSlot >= 0)) padProgram(false);
    if (padUseSlots) {
        const bool idle = (shownSlot < 0 && pendingSlot < 0) || padWaitBootLatch();
        for (unsigned i = 0; i < kDirectSlots; ++i) {
            auto &slot = directSlots[i];
            if (!slot.memory || (!idle && (int(i) == shownSlot || int(i) == pendingSlot))) continue;
            if (!native_ufs_dpu_map(i, nullptr, 0)) continue;
            slot.memory->complete();
            OSSafeReleaseNULL(slot.memory);
            OSSafeReleaseNULL(slot.surface);
            padSlotUncached[i] = false;
        }
        IOFreeData(directPages, 8192 * sizeof(uint64_t));
        directPages = nullptr;
        padUseSlots = false;
    }
    OSSafeReleaseNULL(padShownView);
    OSSafeReleaseNULL(padNextView);
    padPending = nullptr;
    padActiveRequest = nullptr;
    padReady = padQualified = padTried = padTailShown = false;
    padHaveDirectCounter = false;
    padMeasuredSwap = nullptr;
    padBlanked = false;
    padRetryAt = 0;
    opd2404_scanout_latched(nullptr, 0, 0);
    OSSafeReleaseNULL(padTimer);
    if (padPackWorker) {
        thread_call_cancel_wait(padPackWorker);
        thread_call_free(padPackWorker);
        padPackWorker = nullptr;
    }
    for (auto &map : padBacking) { OSSafeReleaseNULL(map); }
    for (auto &entry : padSources) {
        OSSafeReleaseNULL(entry.view);
        entry = {};
    }
    OSSafeReleaseNULL(padDpuMap);
    if (padHalfRow) { IOFreeData(padHalfRow, 12000); padHalfRow = nullptr; }
}
