// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOLocks.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOCommandGate.h>
extern "C" IOReturn armcpu_spi_attach(uint32_t, bool, void (*)(void *), void *, uint32_t *, uint64_t *);
extern "C" IOReturn armcpu_spi_mask(uint32_t, bool);
extern "C" uint32_t opd2404_vblank_stats[6];
extern "C" { uint32_t opd2404_gpu_fence_wakeups[2]; }
extern "C" { uint32_t opd2404_gpu_fence_snapshots; }
extern "C" { uint64_t opd2404_fence_dispatch[3]; }
extern "C" { uint32_t opd2404_fence_gate[2]; }
extern "C" { uint64_t opd2404_swap_queue[5]; }
extern "C" { uint64_t opd2404_swap_history_skipped; }
extern "C" { uint64_t opd2404_committed_swaps[3]; }

#if PAD_DPU_COMMIT_ACTIVE
extern "C" int opd2404_dpu_overlap_mode;
static bool padOverlapEnabled() {
    return __atomic_load_n(&opd2404_dpu_overlap_mode, __ATOMIC_RELAXED) != 0;
}

static bool padSerializeSwapQueue(void *, void *, OSSerialize *serializer) {
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    const struct { const char *key; uint64_t value; } fields[] = {
        {"UptimeNS", ns},
        {"OverlapEnabled", padOverlapEnabled()},
        {"Activated", __atomic_load_n(&opd2404_committed_swaps[0], __ATOMIC_RELAXED)},
        {"NextQueuedAtLatch", __atomic_load_n(&opd2404_committed_swaps[1], __ATOMIC_RELAXED)},
        {"OwnerChanged", __atomic_load_n(&opd2404_committed_swaps[2], __ATOMIC_RELAXED)},
    };
    OSSharedPtr<OSDictionary> sample(OSDictionary::withCapacity(sizeof(fields) / sizeof(fields[0])), OSNoRetain);
    if (!sample) return false;
    for (const auto &field : fields) {
        OSSharedPtr<OSNumber> value(OSNumber::withNumber(field.value, 64), OSNoRetain);
        if (!value || !sample->setObject(field.key, value.get())) return false;
    }
    return sample->serialize(serializer);
}
#else
static bool padOverlapEnabled() { return false; }
#endif

// Only the primary framebuffer gate publishes classified direct latches.
static uint32_t padScanoutGeneration;

// The stock display controller has one level summary (SPI 83). Subscribe to
// its left INTF vblank only. CTL completion still requires both DSI links.
static constexpr unsigned padDisplayIntid = 32 + 83, padLeftVblank = 1u << 27;
static struct {
    IOSimpleLock *lock;
    IOTimerEventSource *source;
    IOTimerEventSource *fenceTimer;
    IOInterruptEventSource *fenceSource;
    IOCommandGate *fenceGate;
    IOWorkLoop *fenceLoop;
    OSObject *fenceDisplay;
    const OriginalLegacySwapRequest *fenceOwner;
    uint64_t nextWait, activeWait;
    uint32_t fenceTarget, issued, retired;
    uint64_t readyAt;
    uint32_t readyFrame[2];
    bool targetKnown, snapshotReady;
    volatile uint32_t *regs;
    uint64_t absolute, continuous;
    bool registered, active, failed;
} padVblank;

// The GPU worker reads this ticket before it samples both rings under its
// scheduler lock. A canceled or rearmed swap cannot inherit that sample.
extern "C" uint64_t opd2404_display_gpu_wait_ticket()
{
    return __atomic_load_n(&padVblank.activeWait, __ATOMIC_ACQUIRE);
}

static void padClearGpuWaitLocked()
{
    __atomic_store_n(&padVblank.activeWait, uint64_t(0), __ATOMIC_RELEASE);
    padVblank.fenceOwner = nullptr;
    padVblank.fenceTimer = nullptr;
    padVblank.snapshotReady = false;
}

extern "C" void opd2404_display_gpu_completed(uint64_t ticket, uint32_t issued, uint32_t retired)
{
    if (!ticket || ticket != opd2404_display_gpu_wait_ticket()) return;
    IOCommandGate *gate = nullptr;
    IOWorkLoop *loop = nullptr;
    OSObject *display = nullptr;
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    if (ticket == __atomic_load_n(&padVblank.activeWait, __ATOMIC_RELAXED) &&
        (!padVblank.targetKnown || int32_t(retired - padVblank.fenceTarget) >= 0)) {
        padVblank.issued = issued;
        padVblank.retired = retired;
        padVblank.readyAt = mach_absolute_time();
        padVblank.readyFrame[0] = padVblank.regs[0x360ac / 4];
        padVblank.readyFrame[1] = padVblank.regs[0x370ac / 4];
        padVblank.snapshotReady = true;
        __atomic_store_n(&padVblank.activeWait, uint64_t(0), __ATOMIC_RELEASE);
        __atomic_add_fetch(&opd2404_gpu_fence_wakeups[1], 1u, __ATOMIC_RELAXED);
        if (PAD_DPU_FENCE_GATE && padVblank.fenceGate) {
            gate = padVblank.fenceGate;
            loop = padVblank.fenceLoop;
            display = padVblank.fenceDisplay;
            gate->retain();
            loop->retain();
            display->retain();
        } else if (padVblank.fenceSource)
            padVblank.fenceSource->interruptOccurred(nullptr, nullptr, 0);
        else
            padVblank.fenceTimer->setTimeoutUS(1);
    }
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    if (gate) {
        // fencePass calls us from thread context after dropping both GPU locks.
        // Never re-enter an existing display transaction or wait for its gate.
        const auto result = loop->inGate() ? kIOReturnCannotLock :
            gate->attemptCommand(reinterpret_cast<void *>(uintptr_t(ticket)), gate);
        if (result != kIOReturnSuccess) {
            const auto flags = IOSimpleLockLockDisableInterrupt(padVblank.lock);
            if (padVblank.fenceGate == gate && padVblank.nextWait == ticket && padVblank.snapshotReady) {
                __atomic_fetch_add(&opd2404_fence_gate[1], 1u, __ATOMIC_RELAXED);
                padVblank.fenceTimer->setTimeoutUS(1);
            }
            IOSimpleLockUnlockEnableInterrupt(padVblank.lock, flags);
        }
        gate->release();
        loop->release();
        display->release();
    }
}

static void padSetVblankLocked(bool on)
{
    if (!padVblank.regs || padVblank.active == on) return;
    auto *regs = padVblank.regs;
    const uint32_t mask = regs[0x1010 / 4];
    if (!on) regs[0x1010 / 4] = mask & ~padLeftVblank;
    regs[0x1018 / 4] = padLeftVblank;
    __asm__ volatile("dsb sy" ::: "memory");
    if (on) {
        regs[0x1010 / 4] = mask | padLeftVblank;
        __asm__ volatile("dsb sy" ::: "memory");
    }
    padVblank.active = on;
}

static void padDisplayIrq(void *)
{
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    auto *regs = padVblank.regs;
    if (regs && padVblank.source && padVblank.active &&
        (regs[0x1014 / 4] & regs[0x1010 / 4] & padLeftVblank)) {
        padVblank.absolute = mach_absolute_time();
        padVblank.continuous = mach_continuous_time();
        regs[0x1018 / 4] = padLeftVblank;
        __asm__ volatile("dsb sy" ::: "memory");
        ++opd2404_vblank_stats[1];
        // The framebuffer gate also services passive timer callouts when its
        // workloop has no active event-source thread. Dispatch through the
        // same gated callout used for normal latch completion.
        padVblank.source->setTimeoutUS(1);
    } else if (regs && regs[0x10 / 4]) {
        // An unhandled subcontroller owns this assertion. Mask our exclusive
        // GIC route without acknowledging another peripheral's status.
        padVblank.failed = true;
        padSetVblankLocked(false);
        armcpu_spi_mask(padDisplayIntid, true);
        ++opd2404_vblank_stats[4];
    }
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
}
