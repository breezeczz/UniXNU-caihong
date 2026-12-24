// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOLocks.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include "PadDpuPanelData.h"
#include "PadDpuPlanes.h"
#include "PadDpuRm.h"
#include "PadDpuSurface.h"
#include "PadDpuUbwc.h"
#include "PadDpuColor.h"
#include "PadDpuLutDma.h"
#include "PadDpuWriteback.h"
#include "PadDpuDsc.h"
#include "PadDpuBringup.h"
#include "PadDpuPower.h"
static struct { uint32_t qualified, computedMatch, synthesized, restored, sent, errors; } padDscDiag;
extern "C" void native_ufs_dpu_smmu_info(uint32_t [6]) __attribute__((weak_import));
extern "C" bool native_ufs_dpu_smmu_rearm(void) __attribute__((weak_import));
static struct { uint32_t decoder, boot[3], configured, rejected, ready; } padUbwcDiag;
extern "C" bool opd2404_dpu_ubwc_ready(void) {
    return __atomic_load_n(&padUbwcDiag.ready,__ATOMIC_ACQUIRE)!=0;
}
extern "C" uint32_t native_ufs_dpu_writeback(IOBufferMemoryDescriptor *) __attribute__((weak_import));
extern "C" void native_ufs_dpu_step(unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned)
    __attribute__((weak_import));
// A synchronous request owns the wired target across command-gate entries.
// Neither CPU pass runs while a DMA engine still owns the buffer.
struct PadWbTarget {
    uint16_t *pixels;
    unsigned w, h;
    enum Phase { Begin, Prime, Read, Done } phase=Begin;
    uint8_t *data=nullptr;
    pad_dpu::wb::Frame frame{};
    void prepare() {
        pad_dpu::wb::seed(data);
        flush_dcache64(reinterpret_cast<uintptr_t>(data),pad_dpu::wb::bytes,false);
    }
    void readback(bool whole) {
        flush_dcache64(reinterpret_cast<uintptr_t>(data),pad_dpu::wb::bytes,false);
        frame=pad_dpu::wb::readFrame(data,whole,pixels,w,h);
    }
};
enum PadPanelOp : unsigned {
    PadSetRefresh=0, PadSetCabc, PadCapture, PadEndCapture, PadColdReset,
    PadSetHsic, PadSetDither, PadSetIgc, PadSetGamut, PadReleaseDma45, PadSetDim,
};
extern "C" int opd2404_dpu_concurrent_wb __attribute__((weak_import));
extern "C" volatile int opd2404_dpu_gc_override __attribute__((weak_import));
extern "C" volatile int opd2404_dpu_wide_scanout __attribute__((weak_import));
static struct {
    uint64_t elapsed, yielded;
    uint32_t captures, overlaps, latches, longestHeld;
} padWbTime;
static struct {
    uint32_t started, complete, failed, drainFailed, tap, irq, pending, fsr, lines[2], coverage, checksum;
    uint32_t dbg[8];
    uint64_t full[2];
} padWbDiag;
static struct {
    uint32_t gamma, middle, end, matrices, loc, func, flushed, failed, timeout, denied;
    uint32_t offsets, hsic, dither, igc, gamut, colorId, lutOk, lutFail, lutLastSt;
    int64_t last[15];
} padColorDiag;
extern "C" uint64_t pad_surface_plane_offset(OSObject *, uint32_t);
extern "C" uint64_t pad_surface_plane_size(OSObject *, uint32_t);
extern "C" uint64_t pad_surface_plane_width(OSObject *, uint32_t);
extern "C" uint64_t pad_surface_plane_height(OSObject *, uint32_t);
extern "C" uint64_t pad_surface_plane_element(OSObject *, uint32_t);
// IOSurface::copy_value always writes the seed, even if the key is absent.
extern "C" OSObject *pad_surface_copy_value(OSObject *, const char *, uint32_t *)
    __attribute__((nonnull(1, 2, 3)));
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
extern "C" int opd2404_panel_active_hz;
extern "C" int opd2404_panel_auto_hz;
extern "C" int opd2404_panel_auto_min_hz;
extern "C" uint32_t opd2404_panel_hz_switches;
extern "C" uint64_t opd2404_panel_auto_stats[16];
extern "C" volatile uint32_t opd2404_gpu_busy_pct __attribute__((weak_import));
extern "C" uint32_t native_ufs_dpu_live(unsigned) __attribute__((weak_import));
extern "C" int opd2404_panel_set_hz(int hz);
extern "C" volatile uint32_t native_legacy_swapstat[16];
extern "C" volatile uint32_t native_legacy_direct[14];
extern "C" unsigned opd2404_display_queue_events[3];
extern "C" uint32_t opd2404_flip_stats[5];
extern "C" int opd2404_dpu_ubwc_scanout;
extern "C" uint32_t opd2404_dpu_ubwc_flips;
extern "C" int opd2404_dpu_reuse_layout __attribute__((weak_import));
struct PadProgramTotals { uint64_t calls, writes, ticks; };
static PadProgramTotals padPrograms[3][2];
extern "C" bool opd2404_surface_fences(const PadDpuSurface *, unsigned, uint32_t *, uint32_t *,
                                       uint32_t *) __attribute__((weak_import));
static struct {
    uint32_t precise, skipped, global, scaledUbwc, rejects, retries, rescued, stuck;
    uint32_t video8, video10, fmt10, fmtFp16, fmtHdr, layers[5], noRoute, csc, scaled;
    uint32_t noSurface, noPlan, newSlot, descriptor, companion, empty;
    uint32_t refused[11], lastAliases, pendingGlobal, pendingExact, noSnapshot, unrelated;
    uint32_t scaledFormat, scaledWidth, scaledHeight, scaledPitch;
    uint32_t ubwcSamples, ubwcDataErrors, ubwcMetaErrors, ubwcLastData, ubwcLastMeta, ubwcErrorPipes;
    uint32_t deferred, idleWake, resolvedWake, shortWake, globalWake, resolvedTimer;
    uint32_t rmBorrows, rmDma45, rmMultiRect, rmReleases, flipFlips, flipBitsSeen, bgArgb, dimArgb;
} padDpuPerf;
extern "C" uint32_t opd2404_manifest_diag[14] __attribute__((weak_import));
extern "C" uint32_t opd2404_dpu_proofs[3] __attribute__((weak_import));
extern "C" uint32_t opd2404_ubwc_table_stats[6] __attribute__((weak_import));
static uint64_t padMappingSerial;

static inline void padDpuCount(uint32_t &n) {
    __atomic_fetch_add(&n, 1u, __ATOMIC_RELAXED);
}

// The display gate publishes the physical key of each scaled or UBWC-companion
// RGB buffer before querying producers until both interfaces latch its
// replacement. Producers check the imported buffer, including a separate
// compressed allocation.
extern "C" void opd2404_scanout_released(void) __attribute__((weak_import));
extern "C" uint32_t opd2404_scanout_waits[7] __attribute__((weak_import));
extern "C" uint32_t opd2404_alias_writes[2] __attribute__((weak_import));
// Copy page-table identities only. The GPU scheduler must never call back
// into the display workloop or take its gate while resolving a write.
static PadDpuSurface padScanKeys[8];
static uint32_t padScanMask;
extern "C" unsigned opd2404_scanout_keys(PadDpuSurface *out) {
    uint32_t mask=__atomic_load_n(&padScanMask,__ATOMIC_ACQUIRE);
    unsigned count=0;
    while (mask) {
        const unsigned i=__builtin_ctz(mask);
        mask&=mask-1;
        const auto &slot=padScanKeys[i];
        const auto serial=__atomic_load_n(&slot.mapping,__ATOMIC_ACQUIRE);
        if (!serial) continue;
        PadDpuSurface s{__atomic_load_n(&slot.first,__ATOMIC_RELAXED),
            __atomic_load_n(&slot.middle,__ATOMIC_RELAXED),__atomic_load_n(&slot.last,__ATOMIC_RELAXED),
            __atomic_load_n(&slot.iova,__ATOMIC_RELAXED),__atomic_load_n(&slot.pages,__ATOMIC_RELAXED),serial};
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&slot.mapping,__ATOMIC_RELAXED)==serial) out[count++]=s;
    }
    return count;
}
static struct {
    uint64_t shown[4], next[4], preparing[4], anchors[4];
    uint32_t armed, repeated, writes, onScreen, beforeLatch, onAnchor, unknown;
    uint32_t linear, reserved, canceled;
} padPlaneUse;
extern "C" bool opd2404_scanout_busy(uint64_t first) {
    if (!first) return false;
    for (unsigned i=0; i<4; ++i) {
        // Each handoff publishes the successor before clearing its predecessor.
        if (__atomic_load_n(padPlaneUse.preparing+i,__ATOMIC_ACQUIRE)==first ||
            __atomic_load_n(padPlaneUse.next+i,__ATOMIC_ACQUIRE)==first ||
            __atomic_load_n(padPlaneUse.shown+i,__ATOMIC_ACQUIRE)==first) return true;
    }
    return false;
}
extern "C" void opd2404_dpu_note_write(uint64_t first) {
    if (!first) { padDpuCount(padPlaneUse.unknown); return; }
    padDpuCount(padPlaneUse.writes);
    for (unsigned i=0;i<4;++i) {
        if (__atomic_load_n(padPlaneUse.shown+i,__ATOMIC_ACQUIRE)==first)
            padDpuCount(padPlaneUse.onScreen);
        if (__atomic_load_n(padPlaneUse.next+i,__ATOMIC_ACQUIRE)==first)
            padDpuCount(padPlaneUse.beforeLatch);
        if (__atomic_load_n(padPlaneUse.anchors+i,__ATOMIC_ACQUIRE)==first)
            padDpuCount(padPlaneUse.onAnchor);
    }
}

static struct {
    uint32_t failure, failedRate, esdCfg[2], esdIo[2], resetCfg;
    uint32_t measuredMilliHz[2], ack[2], intStatus[2], failedPacket;
    uint32_t txErrors, txPackets, rollback, rollbackFailures;
    uint32_t standby, resume, reinit, esd, esdFlags, esdFailures;
    uint32_t modeWaits, modeTimeouts;
} padPanelDiag;

static struct {
    bool valid;
    uint32_t vig[4][12]; // 00,08,0c,10,14,24,30,34,38,100,104,108
    uint32_t lm[4][8];   // 00,04,08,10,68,6c,80,84
    uint32_t ctl[24];    // 00..0c,14,18,40..4c,70..7c,a0..ac,b8..c4,e4,e8,f4,fc
    uint32_t pixels[8];  // live shown L0 pixel samples
    uint32_t pixMeta[4]; // w, h, stride, len
    uint32_t bootUnderrun[2];
    uint32_t clearCount;
    uint32_t staleTransRescued;
    uint32_t retireFailCount;
    uint32_t unvalReqCount;
    uint32_t unvalMeta[4]; // updated, disabled, bg, layers
    uint32_t liveSnap[16]; // trans,pend,act,famCur,famPend,pendVal,fence,fMs,timed,flReg,flMask,valCnt,lastExit,actBits,fTarget,fRet
    uint32_t clearSnap[16];
    uint32_t collapsedMmioBlocked;
    uint32_t collapsedMmioLastOff;
} padDpuDiag;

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
// left DSI INTF_1 vblank (bit 27), optional external DP INTF_0 vblank (bit 25),
// INTF_0/1/2 underruns (bits 24/26/28, storm-guarded), and one-shot WB1/2 DONE (bits 1/4).
static constexpr unsigned padDisplayIntid = 32 + 83, padLeftVblank = 1u << 27, padExtVblank = 1u << 25;
static constexpr uint32_t padIntfUnderrun[3] = { 1u << 24, 1u << 26, 1u << 28 };
static constexpr uint32_t padAllUnderrun = (1u << 24) | (1u << 26) | (1u << 28);
static constexpr uint32_t padUnderrunStormLimit = 64u;
static struct {
    uint32_t underrun[3], underrunMasked, wbIrq, wbWake, wbTimeout;
} padIrqDiag;
typedef void (*PadExtVblankCb)(uint64_t absTime, uint64_t contTime, void *ctx);
static struct {
    PadExtVblankCb cb;
    void *ctx;
    bool active;
    uint32_t count;
} padExtIrq;
static struct {
    IOSimpleLock *lock;
    IOTimerEventSource *source;
    IOInterruptEventSource *irqSource;
    IOInterruptEventSource *wbIrqSource;
    uint32_t wbDoneMask, wbDoneSeen;
    IOTimerEventSource *fenceTimer;
    IOInterruptEventSource *fenceSource;
    IOCommandGate *fenceGate;
    IOWorkLoop *fenceLoop;
    OSObject *fenceDisplay;
    IOCommandGate *hzGate;
    OSObject *hzDisplay;
    IOInterruptEventSource *autoWakeSource;
    uint64_t lastInputAbs;
    const OriginalLegacySwapRequest *fenceOwner;
    uint64_t nextWait, activeWait;
    uint32_t fenceTarget, issued, retired;
    uint64_t readyAt;
    uint32_t readyFrame[2];
    bool targetKnown, snapshotReady;
    volatile uint32_t *regs;
    IOMemoryMap *registerMap;
    uint64_t absolute, continuous;
    bool registered, active, failed, suspended;
} padVblank;

extern "C" volatile uint64_t opd2404_dpu_stuck_since_cnt = 0;
extern "C" volatile uint32_t opd2404_dpu_unrecovered_fail = 0;

static inline uint64_t padDpuRawCntpct(void)
{
    uint64_t v = 0;
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(v));
    return v ? v : 1ULL;
}

extern "C" uint64_t opd2404_display_last_input_abs(void)
{
    return __atomic_load_n(&padVblank.lastInputAbs, __ATOMIC_ACQUIRE);
}

// The GPU worker reads this ticket before it samples both rings under its
// scheduler lock. A canceled or rearmed swap cannot inherit that sample.
extern "C" void opd2404_display_input_activity(uint32_t sourceMask)
{
    const bool isHumanInput = (sourceMask & 0x3u) != 0u;
    if (isHumanInput) {
        const uint64_t now = mach_absolute_time();
        __atomic_store_n(&padVblank.lastInputAbs, now, __ATOMIC_RELEASE);
    }
    const int mode = __atomic_load_n(&opd2404_panel_auto_hz, __ATOMIC_ACQUIRE);
    if (!mode) return;
    const int cur = __atomic_load_n(&opd2404_panel_active_hz, __ATOMIC_ACQUIRE);
    const int wantMax = (mode >= 2) ? 144 : 120;
    if (isHumanInput) {
        if (cur >= wantMax) return;
    } else {
        // GPU cold-start wakeup only exits deep 30 Hz idle without disturbing
        // steady 48/50/60 Hz video cadence locks.
        if (cur >= 48) return;
    }
    if (!padVblank.lock) return;
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    if (padVblank.autoWakeSource && !padVblank.suspended) {
        __atomic_fetch_add(&opd2404_panel_auto_stats[5], 1ULL, __ATOMIC_RELAXED);
        padVblank.autoWakeSource->interruptOccurred(nullptr, nullptr, 0);
    }
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
}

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
        if (!padVblank.suspended && padVblank.regs && opd2404_dpu_bus_live_fast()) {
            padVblank.readyFrame[0] = padVblank.regs[0x360ac / 4];
            padVblank.readyFrame[1] = padVblank.regs[0x370ac / 4];
        } else {
            padVblank.readyFrame[0] = padVblank.readyFrame[1] = 0u;
        }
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

static void padSuspendIrqs(bool suspend)
{
    if (!__atomic_load_n(&padVblank.lock, __ATOMIC_ACQUIRE)) return;
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    if (suspend) {
        padVblank.suspended = true;
        if (padVblank.registered) armcpu_spi_mask(padDisplayIntid, true);
        if (padVblank.regs && opd2404_dpu_bus_live_fast()) {
            padVblank.regs[0x1010 / 4] = 0u;
            padVblank.regs[0x1018 / 4] = 0xffffffffu;
            __asm__ volatile("dsb sy" ::: "memory");
        }
        padVblank.active = false;
        padVblank.wbDoneMask = 0u;
        padClearGpuWaitLocked();
    } else {
        padVblank.suspended = false;
        if (padVblank.registered && !padVblank.failed) armcpu_spi_mask(padDisplayIntid, false);
    }
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
}

static void padSetVblankLocked(bool on)
{
    if (!padVblank.regs || padVblank.suspended || !opd2404_dpu_bus_live_fast()) { if (!on) padVblank.active = false; return; }
    if (padVblank.active == on) return;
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

static void padSetUnderrunIrqLocked(uint32_t bits, bool on)
{
    if (!padVblank.regs || padVblank.suspended || !bits || !opd2404_dpu_bus_live_fast()) return;
    auto *regs = padVblank.regs;
    bits &= padAllUnderrun;
    const uint32_t cur = regs[0x1010 / 4];
    if (!on) {
        regs[0x1010 / 4] = cur & ~bits;
        regs[0x1018 / 4] = bits;
        __asm__ volatile("dsb sy" ::: "memory");
        return;
    }
    if (padVblank.failed) return;
    // Skip any bit previously masked by the storm guard.
    bits &= ~__atomic_load_n(&padIrqDiag.underrunMasked, __ATOMIC_RELAXED);
    if (!bits) return;
    regs[0x1018 / 4] = bits;
    __asm__ volatile("dsb sy" ::: "memory");
    regs[0x1010 / 4] = cur | bits;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void padArmWbIrq(uint32_t bits, bool on)
{
    if (!__atomic_load_n(&padVblank.lock, __ATOMIC_ACQUIRE)) return;
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    auto *regs = padVblank.regs;
    if (regs && !padVblank.failed && !padVblank.suspended && opd2404_dpu_bus_live_fast()) {
        if (on) {
            padVblank.wbDoneSeen &= ~bits;
            padVblank.wbDoneMask |= bits;
            regs[0x1018 / 4] = bits;
            __asm__ volatile("dsb sy" ::: "memory");
            regs[0x1010 / 4] = regs[0x1010 / 4] | bits;
            __asm__ volatile("dsb sy" ::: "memory");
        } else {
            regs[0x1010 / 4] = regs[0x1010 / 4] & ~bits;
            regs[0x1018 / 4] = bits;
            __asm__ volatile("dsb sy" ::: "memory");
            padVblank.wbDoneMask &= ~bits;
            padVblank.wbDoneSeen &= ~bits;
        }
    } else if (!on) {
        padVblank.wbDoneMask &= ~bits;
        padVblank.wbDoneSeen &= ~bits;
    }
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
}

static uint32_t padConsumeWbIrq()
{
    if (!__atomic_load_n(&padVblank.lock, __ATOMIC_ACQUIRE)) return 0u;
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    const uint32_t seen = padVblank.wbDoneSeen;
    padVblank.wbDoneSeen = 0u;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    return seen;
}

extern "C" void opd2404_ext_vblank_register(void (*cb)(uint64_t, uint64_t, void *), void *ctx)
{
    if (!__atomic_load_n(&padVblank.lock, __ATOMIC_ACQUIRE)) {
        padExtIrq.cb = cb;
        padExtIrq.ctx = ctx;
        return;
    }
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    padExtIrq.cb = cb;
    padExtIrq.ctx = ctx;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
}

extern "C" void opd2404_ext_vblank_enable(bool on)
{
    if (!__atomic_load_n(&padVblank.lock, __ATOMIC_ACQUIRE)) {
        padExtIrq.active = on;
        return;
    }
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    auto *regs = padVblank.regs;
    if (regs && !padVblank.failed && !padVblank.suspended && opd2404_dpu_bus_live_fast()) {
        const uint32_t mask = regs[0x1010 / 4];
        if (!on) regs[0x1010 / 4] = mask & ~padExtVblank;
        regs[0x1018 / 4] = padExtVblank;
        __asm__ volatile("dsb sy" ::: "memory");
        if (on) {
            regs[0x1010 / 4] = mask | padExtVblank;
            __asm__ volatile("dsb sy" ::: "memory");
        }
        padSetUnderrunIrqLocked(padIntfUnderrun[0], on);
    }
    padExtIrq.active = on;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
}

extern "C" uint32_t opd2404_ext_vblank_count(void)
{
    return __atomic_load_n(&padExtIrq.count, __ATOMIC_RELAXED);
}

static void padDisplayIrq(void *)
{
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    auto *regs = padVblank.regs;
    bool handled = false;
    PadExtVblankCb extCb = nullptr;
    void *extCtx = nullptr;
    uint64_t extAbs = 0, extCont = 0;
    if (regs && !padVblank.suspended && opd2404_dpu_bus_live_fast()) {
        const uint32_t activeStatus = regs[0x1014 / 4] & regs[0x1010 / 4];
        if (padVblank.source && padVblank.active && (activeStatus & padLeftVblank)) {
            padVblank.absolute = mach_absolute_time();
            padVblank.continuous = mach_continuous_time();
            regs[0x1018 / 4] = padLeftVblank;
            __asm__ volatile("dsb sy" ::: "memory");
            ++opd2404_vblank_stats[1];
            if (padVblank.irqSource)
                padVblank.irqSource->interruptOccurred(nullptr, nullptr, 0);
            else
                padVblank.source->setTimeoutUS(1);
            handled = true;
        }
        if (padExtIrq.active && (activeStatus & padExtVblank)) {
            extAbs = mach_absolute_time();
            extCont = mach_continuous_time();
            regs[0x1018 / 4] = padExtVblank;
            __asm__ volatile("dsb sy" ::: "memory");
            __atomic_fetch_add(&padExtIrq.count, 1u, __ATOMIC_RELAXED);
            extCb = padExtIrq.cb;
            extCtx = padExtIrq.ctx;
            handled = true;
        }
        if (activeStatus & padAllUnderrun) {
            const uint32_t ur = activeStatus & padAllUnderrun;
            regs[0x1018 / 4] = ur;
            uint32_t stormMask = 0u;
            for (unsigned i = 0; i < 3u; ++i) {
                if (!(ur & padIntfUnderrun[i])) continue;
                const uint32_t cnt = __atomic_add_fetch(&padIrqDiag.underrun[i], 1u, __ATOMIC_RELAXED);
                if (cnt >= padUnderrunStormLimit) stormMask |= padIntfUnderrun[i];
            }
            if (stormMask) {
                regs[0x1010 / 4] = regs[0x1010 / 4] & ~stormMask;
                __atomic_fetch_or(&padIrqDiag.underrunMasked, stormMask, __ATOMIC_RELAXED);
            }
            __asm__ volatile("dsb sy" ::: "memory");
            handled = true;
        }
        if (padVblank.wbDoneMask && (activeStatus & padVblank.wbDoneMask)) {
            const uint32_t hit = activeStatus & padVblank.wbDoneMask;
            regs[0x1010 / 4] = regs[0x1010 / 4] & ~hit;
            regs[0x1018 / 4] = hit;
            __asm__ volatile("dsb sy" ::: "memory");
            padVblank.wbDoneSeen |= hit;
            padVblank.wbDoneMask &= ~hit;
            __atomic_fetch_add(&padIrqDiag.wbIrq, 1u, __ATOMIC_RELAXED);
            if (padVblank.wbIrqSource)
                padVblank.wbIrqSource->interruptOccurred(nullptr, nullptr, 0);
            handled = true;
        }
        if (!handled && regs[0x10 / 4]) {
            // An unhandled subcontroller owns this assertion. Mask our exclusive
            // GIC route without acknowledging another peripheral's status.
            padVblank.failed = true;
            padSetVblankLocked(false);
            regs[0x1010 / 4] = regs[0x1010 / 4] & ~(padExtVblank | padAllUnderrun | padVblank.wbDoneMask);
            padVblank.wbDoneMask = 0u;
            padExtIrq.active = false;
            armcpu_spi_mask(padDisplayIntid, true);
            ++opd2404_vblank_stats[4];
        }
    }
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    if (extCb) {
        extCb(extAbs, extCont, extCtx);
    }
}

static int padIssuePanelCommand(PadPanelOp op, unsigned value, PadWbTarget *target=nullptr)
{
    if (!__atomic_load_n(&padVblank.lock, __ATOMIC_ACQUIRE)) return -2;
    IOCommandGate *gate = nullptr;
    OSObject *display = nullptr;
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    if (padVblank.hzGate && padVblank.hzDisplay) {
        gate = padVblank.hzGate;
        display = padVblank.hzDisplay;
        gate->retain();
        display->retain();
    }
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    if (!gate) return -2;
    IOReturn rc;
    for (;;) {
        rc=gate->runCommand(reinterpret_cast<void *>(uintptr_t(value)),
                            reinterpret_cast<void *>(uintptr_t(op)),target);
        if (op!=PadCapture || rc!=kIOReturnSuccess || !target || target->phase==PadWbTarget::Done)
            break;
        if (target->phase==PadWbTarget::Prime) target->prepare();
        else if (target->phase==PadWbTarget::Read) target->readback(value&4u);
        else { rc=kIOReturnInternalError; break; }
    }
    gate->release();
    display->release();
    return rc == kIOReturnSuccess ? 0 : int(rc);
}
extern "C" int opd2404_panel_set_hz(int hz) {
    bool known = hz == 0;
    for (const auto &m : padPanelModes) if (unsigned(hz) == m.hz) known = true;
    return known ? padIssuePanelCommand(PadSetRefresh, unsigned(hz)) : -1;
}
extern "C" int opd2404_panel_set_cabc(unsigned mode) {
    return mode<4 ? padIssuePanelCommand(PadSetCabc,mode) : -1;
}
extern "C" int opd2404_dpu_capture(unsigned tap, uint16_t *pixels, unsigned w, unsigned h) {
    PadWbTarget target{pixels,w,h};
    return tap<6 ? padIssuePanelCommand(PadCapture,tap,&target) : -1;
}
extern "C" int opd2404_dpu_cold_reset_run(void) {
    return padIssuePanelCommand(PadColdReset, 0);
}
extern "C" int opd2404_dpu_set_hsic_run(uint32_t packed) {
    return padIssuePanelCommand(PadSetHsic, packed);
}
extern "C" int opd2404_dpu_set_dither_run(unsigned mode) {
    return mode <= 3u ? padIssuePanelCommand(PadSetDither, mode) : -1;
}
extern "C" int opd2404_dpu_set_igc_run(unsigned mode) {
    return mode <= 2u ? padIssuePanelCommand(PadSetIgc, mode) : -1;
}
extern "C" int opd2404_dpu_set_gamut_run(unsigned mode) {
    return mode <= 2u ? padIssuePanelCommand(PadSetGamut, mode) : -1;
}
extern "C" int opd2404_dpu_set_dim_run(uint32_t argb) {
    return padIssuePanelCommand(PadSetDim, argb);
}
static bool padRmReleaseDpCb(void) {
    return padIssuePanelCommand(PadReleaseDma45, 0u) == 0;
}

extern "C" int opd2404_dpu_regs_report(char *buf, size_t size)
{
    if (!buf || size < 64) return 0;
    IOMemoryMap *map = nullptr;
    if (__atomic_load_n(&padVblank.lock, __ATOMIC_ACQUIRE)) {
        const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
        map=padVblank.registerMap;
        if (map) map->retain();
        IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    }
    if (!map) {
        snprintf(buf, size, "dpu_regs: unmapped\n");
        return 1;
    }
    OSSharedPtr<IOMemoryMap> hold(map, OSNoRetain);
    volatile uint32_t *r = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
    auto rd = [&](unsigned off) -> uint32_t { return opd2404_dpu_bus_live_fast() ? r[off / 4] : 0u; };
    size_t n = 0;
    auto app = [&](const char *fmt, ...) __attribute__((format(printf, 2, 3))) {
        if (n + 1 >= size) return;
        va_list ap;
        va_start(ap, fmt);
        int w = vsnprintf(buf + n, size - n, fmt, ap);
        va_end(ap);
        if (w > 0) n += (size_t(w) < size - n) ? size_t(w) : (size - n - 1);
    };
    const bool busLive = opd2404_dpu_bus_live();
    if (n + 256 < size) n += opd2404_dpu_power_report(buf + n, size - n);
    if (!busLive) {
        app("IRQ_DIAG: underrun=(%u,%u,%u) masked=%#x wb_irq=%u wb_wake=%u wb_to=%u\n",
            padIrqDiag.underrun[0], padIrqDiag.underrun[1], padIrqDiag.underrun[2],
            padIrqDiag.underrunMasked, padIrqDiag.wbIrq, padIrqDiag.wbWake, padIrqDiag.wbTimeout);
        app("MMIO_GUARD: blocked=%u last_off=%#x\n",
            __atomic_load_n(&padDpuDiag.collapsedMmioBlocked, __ATOMIC_RELAXED),
            __atomic_load_n(&padDpuDiag.collapsedMmioLastOff, __ATOMIC_RELAXED));
        app("MDSS: powered off\n");
        return 1;
    }
    const uint32_t st = &native_ufs_dpu_state ? native_ufs_dpu_state : 0u;
    const uint32_t sctlr = &native_ufs_dpu_live ? native_ufs_dpu_live(0) : 0xffffffffu;
    const uint32_t fsr = &native_ufs_dpu_live ? native_ufs_dpu_live(1) : 0xffffffffu;
    app("SMMU: state=%#x sctlr=%#x fsr=%#x boot_underrun=(%u,%u) ubwc=(mode=%d flips=%u)\n",
        st, sctlr, fsr, padDpuDiag.bootUnderrun[0], padDpuDiag.bootUnderrun[1],
        __atomic_load_n(&opd2404_dpu_ubwc_scanout, __ATOMIC_RELAXED),
        __atomic_load_n(&opd2404_dpu_ubwc_flips, __ATOMIC_RELAXED));
    if (&native_ufs_dpu_smmu_info) {
        uint32_t si[6] = {};
        native_ufs_dpu_smmu_info(si);
        app("SMMU_INFO: slots=%u slot_bytes=%#x cold=%u tlb_range=%u tlb_all=%u rearm=%u\n",
            si[0], si[1], si[2], si[3], si[4], si[5]);
    }
    app("IRQ_DIAG: underrun=(%u,%u,%u) masked=%#x wb_irq=%u wb_wake=%u wb_to=%u en=%#x st=%#x\n",
        padIrqDiag.underrun[0], padIrqDiag.underrun[1], padIrqDiag.underrun[2],
        padIrqDiag.underrunMasked, padIrqDiag.wbIrq, padIrqDiag.wbWake, padIrqDiag.wbTimeout,
        rd(0x1010), rd(0x1014));
    app("SWAP_STAT: val=%u kick=%u busy=%u notrdy=%u unval=%u fwait=%u ret=%u maxval=%u | qev=(tm=%u clr=%u cnt=%u) flip=(st=%u sub=%u lat=%u late=%u) dir_fwait=(cnt=%u slow=%u) rescue=(stale=%u retfail=%u unval=%u:%#x/%#x/%#x) mmio_guard=(%u,%#x)\n",
        native_legacy_swapstat[0], native_legacy_swapstat[1], native_legacy_swapstat[2],
        native_legacy_swapstat[3], native_legacy_swapstat[4], native_legacy_swapstat[6],
        native_legacy_swapstat[11], native_legacy_swapstat[15],
        opd2404_display_queue_events[0], opd2404_display_queue_events[1], opd2404_display_queue_events[2],
        opd2404_flip_stats[0], opd2404_flip_stats[1], opd2404_flip_stats[2], opd2404_flip_stats[3],
        native_legacy_direct[9], native_legacy_direct[12],
        padDpuDiag.staleTransRescued, padDpuDiag.retireFailCount, padDpuDiag.unvalReqCount,
        padDpuDiag.unvalMeta[0], padDpuDiag.unvalMeta[1], padDpuDiag.unvalMeta[2],
        __atomic_load_n(&padDpuDiag.collapsedMmioBlocked, __ATOMIC_RELAXED),
        __atomic_load_n(&padDpuDiag.collapsedMmioLastOff, __ATOMIC_RELAXED));
    app("PANEL: hz=%d measured_mHz=%u/%u tx=%u errors=%u packet=%#x rollback=%u/%u ack=%#x/%#x standby=%u resume=%u reinit=%u esd=%u/%u/%u\n",
        opd2404_panel_active_hz, padPanelDiag.measuredMilliHz[0], padPanelDiag.measuredMilliHz[1],
        padPanelDiag.txPackets, padPanelDiag.txErrors, padPanelDiag.failedPacket, padPanelDiag.rollback,
        padPanelDiag.rollbackFailures, padPanelDiag.ack[0], padPanelDiag.ack[1],
        padPanelDiag.standby, padPanelDiag.resume, padPanelDiag.reinit, padPanelDiag.esd, padPanelDiag.esdFlags, padPanelDiag.esdFailures);
    app("PANEL_IO: failed=%u mHz=%u cfg=%#x/%#x io=%#x/%#x reset=%#x\n", padPanelDiag.failure,
        padPanelDiag.failedRate, padPanelDiag.esdCfg[0], padPanelDiag.esdCfg[1], padPanelDiag.esdIo[0],
        padPanelDiag.esdIo[1], padPanelDiag.resetCfg);
    app("DPU_PATH: precise=%u bypassed=%u global=%u scaled_ubwc=%u rejected=%u reflushed=%u rescued=%u stuck=%u\n",
        padDpuPerf.precise, padDpuPerf.skipped, padDpuPerf.global, padDpuPerf.scaledUbwc,
        padDpuPerf.rejects, padDpuPerf.retries, padDpuPerf.rescued, padDpuPerf.stuck);
    app("PLANES: layers=%u/%u/%u/%u nv12=%u p010=%u rgb10=%u fp16=%u hdr=%u csc=%u scaled=%u no_route=%u\n",
        padDpuPerf.layers[1],padDpuPerf.layers[2],padDpuPerf.layers[3],padDpuPerf.layers[4],
        padDpuPerf.video8,padDpuPerf.video10,padDpuPerf.fmt10,padDpuPerf.fmtFp16,padDpuPerf.fmtHdr,
        padDpuPerf.csc,padDpuPerf.scaled,padDpuPerf.noRoute);
    app("RM: borrow=%u dma45=%u mr=%u rel=%u flip=%u(%#x) bg=%#x dim=%#x\n",
        padDpuPerf.rmBorrows,padDpuPerf.rmDma45,padDpuPerf.rmMultiRect,padDpuPerf.rmReleases,
        padDpuPerf.flipFlips,padDpuPerf.flipBitsSeen,padDpuPerf.bgArgb,padDpuPerf.dimArgb);
    app("FENCE_FALLBACK: off=%u plan=%u slot=%u descriptor=%u layout=%u empty=%u lock=%u alias=%u pages=%u "
        "unavailable=%u key=%u incomplete=%u epoch=%u pending_global=%u pending_precise=%u no_snapshot=%u\n",
        padDpuPerf.noSurface,padDpuPerf.noPlan,padDpuPerf.newSlot,padDpuPerf.descriptor,padDpuPerf.companion,
        padDpuPerf.empty,padDpuPerf.refused[3],padDpuPerf.refused[4],padDpuPerf.lastAliases,
        padDpuPerf.refused[5],padDpuPerf.refused[6],padDpuPerf.refused[7],padDpuPerf.refused[8],
        padDpuPerf.pendingGlobal,padDpuPerf.pendingExact,padDpuPerf.noSnapshot);
    app("FENCE_RETRY: deferred=%u idle=%u scoped_wake=%u shortened=%u global_wake=%u scoped_timer=%u\n",
        padDpuPerf.deferred,padDpuPerf.idleWake,padDpuPerf.resolvedWake,padDpuPerf.shortWake,
        padDpuPerf.globalWake,padDpuPerf.resolvedTimer);
    if (&opd2404_dpu_proofs) {
        app("FENCE_PAGES: cached=%u walked=%u single_conflict=%u\n",
            __atomic_load_n(opd2404_dpu_proofs,__ATOMIC_RELAXED),
            __atomic_load_n(opd2404_dpu_proofs+1,__ATOMIC_RELAXED),
            __atomic_load_n(opd2404_dpu_proofs+2,__ATOMIC_RELAXED));
    }
    if (&opd2404_manifest_diag) {
        uint32_t v[14];
        for (unsigned i=0; i<14; ++i) v[i]=__atomic_load_n(opd2404_manifest_diag+i,__ATOMIC_RELAXED);
        app("MANIFEST: issued=%u missing=%u partial=%u reasons=%#x collect_failed=%u collected=%u max_targets=%u alias=%u\n",
            v[0],v[1],v[2],v[3],v[4],v[5],v[6],v[7]);
        app("FENCE_SCOPED: unrelated=%u different=%u unproven=%u partial_maps=%u ws_maps=%u small_maps=%u "
            "last_bytes=%u last_access=%u current_pages=%u\n",padDpuPerf.unrelated,padDpuPerf.refused[9],
            padDpuPerf.refused[10],v[8],v[9],v[10],v[11],v[12],v[13]);
    }
    for (unsigned kind=0;kind<3;++kind) {
        for (unsigned fast=0;fast<2;++fast) {
            const auto &p=padPrograms[kind][fast];
            uint64_t ns=0;
            absolutetime_to_nanoseconds(__atomic_load_n(&p.ticks,__ATOMIC_RELAXED),&ns);
            app("DPU_PROGRAM: kind=%s path=%s calls=%llu writes=%llu ns=%llu\n",
                kind==0?"rgb":(kind==1?"scaled":"video"),fast?"address":"full",
                static_cast<unsigned long long>(__atomic_load_n(&p.calls,__ATOMIC_RELAXED)),
                static_cast<unsigned long long>(__atomic_load_n(&p.writes,__ATOMIC_RELAXED)),
                static_cast<unsigned long long>(ns));
        }
    }
    app("SCALED_SOURCE: fourcc=%#x width=%u height=%u pitch=%u\n",
        padDpuPerf.scaledFormat,padDpuPerf.scaledWidth,padDpuPerf.scaledHeight,padDpuPerf.scaledPitch);
    app("UBWC_TOP: decoder=%#x dt=%#x boot=%#x/%#x/%#x active=%#x/%#x/%#x configured=%u rejected=%u ready=%u\n",
        padUbwcDiag.decoder,padUbwcVersion,padUbwcDiag.boot[0],padUbwcDiag.boot[1],padUbwcDiag.boot[2],
        rd(0x144),rd(0x150),rd(0x154),padUbwcDiag.configured,padUbwcDiag.rejected,opd2404_dpu_ubwc_ready());
    app("UBWC_STATUS: checks=%u data_errors=%u meta_errors=%u last_data=%#x last_meta=%#x pipes=%#x\n",
        padDpuPerf.ubwcSamples,padDpuPerf.ubwcDataErrors,padDpuPerf.ubwcMetaErrors,
        padDpuPerf.ubwcLastData,padDpuPerf.ubwcLastMeta,padDpuPerf.ubwcErrorPipes);
    if (&opd2404_ubwc_table_stats) {
        uint32_t t[6];
        for (unsigned i=0; i<6; ++i) t[i]=__atomic_load_n(opd2404_ubwc_table_stats+i,__ATOMIC_RELAXED);
        app("UBWC_TABLE: direct=%u comp=%u peak=%u added=%u rejected=%u cleared=%u\n",
            t[0],t[1],t[2],t[3],t[4],t[5]);
    }
    app("PLANE_USE: armed=%u repeated=%u writes=%u live_write=%u pending_write=%u anchor_write=%u unknown=%u linear=%u reserved=%u canceled=%u\n",
        padPlaneUse.armed,padPlaneUse.repeated,padPlaneUse.writes,padPlaneUse.onScreen,
        padPlaneUse.beforeLatch,padPlaneUse.onAnchor,padPlaneUse.unknown,
        padPlaneUse.linear,padPlaneUse.reserved,padPlaneUse.canceled);
    if (&opd2404_scanout_waits) {
        uint32_t w[7];
        for (unsigned i=0;i<7;++i) w[i]=__atomic_load_n(opd2404_scanout_waits+i,__ATOMIC_RELAXED);
        app("SCAN_WAIT: blocked=%u ready=%u timeout=%u max_us=%u sleepers=%u epochs=%u drained=%u\n",
            w[0],w[1],w[2],w[3],w[4],w[5],w[6]);
    }
    if (&opd2404_alias_writes)
        app("SCAN_ALIAS: checked=%u blocked=%u\n",
            __atomic_load_n(opd2404_alias_writes,__ATOMIC_RELAXED),
            __atomic_load_n(opd2404_alias_writes+1,__ATOMIC_RELAXED));
    app("DSC: valid=%#x match=%#x synth=%u restored=%u pps=%u errors=%u\n",
        padDscDiag.qualified,padDscDiag.computedMatch,padDscDiag.synthesized,
        padDscDiag.restored,padDscDiag.sent,padDscDiag.errors);
    for (unsigned i=0;i<4;++i) {
        auto lane=pad_dpu::dsc::snapshot(rd,i);
        app("DSC%u: cmn=%#x flow=%#x mux=%#x cfg=%#x compression=%#x picture=%#x slice=%#x chunk=%u\n",
            i,lane.cmnMain,lane.dataFlow,lane.mux,lane.config,lane.fields[0],lane.fields[1],lane.fields[2],lane.fields[3]);
        if (i==0) {
            app("DSC_PROFILE:");
            for (auto v:lane.fields) app(" %x",v);
            app("\n");
        }
    }
    app("MODE_QUEUE: waited=%u timeout=%u\n",padPanelDiag.modeWaits,padPanelDiag.modeTimeouts);
    app("COLOR: gamma=%u mid=%u end=%u matrix=%u off=%u loc=%u fn=%u committed=%u failed=%u timeout=%u refused=%u\n",
        padColorDiag.gamma,padColorDiag.middle,padColorDiag.end,padColorDiag.matrices,padColorDiag.offsets,
        padColorDiag.loc,padColorDiag.func,padColorDiag.flushed,padColorDiag.failed,padColorDiag.timeout,padColorDiag.denied);
    app("COLOR_EXT: id=%u hsic=%#x dither=%u igc=%u gamut=%u lut=(ok=%u fail=%u st=%#x) pa0=%#x dd0=%#x igc0=%#x gmt0=%#x\n",
        padColorDiag.colorId, padColorDiag.hsic, padColorDiag.dither, padColorDiag.igc, padColorDiag.gamut,
        padColorDiag.lutOk, padColorDiag.lutFail, padColorDiag.lutLastSt,
        rd(0x55800), rd(0x5582c), rd(0x56264), rd(0x56000));
    if (padColorDiag.matrices) {
        app("COLOR_MATRIX:");
        for (int64_t c : padColorDiag.last) app(" %lld",(long long)c);
        app("\n");
    }
    for (unsigned i=0; i<4; ++i) {
        const unsigned p=0x56700+i*0x2000, v=0x5000+i*0x2000;
        app("DSPP%u: pcc=%#x diag=%#x/%#x/%#x gc=%#x csc=%#x uv=%#x scale=%#x\n",i,
            rd(p),rd(p+0x10),rd(p+0x20),rd(p+0x30),rd(p+0xc0),rd(v+0x1a00),rd(v+0x18),rd(v+0xa04));
    }
    app("WB_WAIT: calls=%u elapsed_us=%llu yielded_us=%llu overlapping=%u latches=%u max_hold_us=%u\n",
        padWbTime.captures,static_cast<unsigned long long>(padWbTime.elapsed),
        static_cast<unsigned long long>(padWbTime.yielded),padWbTime.overlaps,
        padWbTime.latches,padWbTime.longestHeld);
    app("WRITEBACK: begin=%u done=%u failed=%u drain_fail=%u tap=%u irq=%#x pending=%#x fsr=%#x lines=%u/%u coverage=%u hash=%#x full=%#llx/%#llx dbg=(%u/%u %#x %#x %#x %#x %#x %#x)\n",
        padWbDiag.started,padWbDiag.complete,padWbDiag.failed,padWbDiag.drainFailed,padWbDiag.tap,
        padWbDiag.irq,padWbDiag.pending,padWbDiag.fsr,padWbDiag.lines[0],padWbDiag.lines[1],
        padWbDiag.coverage,padWbDiag.checksum,
        static_cast<unsigned long long>(padWbDiag.full[0]),static_cast<unsigned long long>(padWbDiag.full[1]),
        padWbDiag.dbg[0],padWbDiag.dbg[1],padWbDiag.dbg[2],padWbDiag.dbg[3],
        padWbDiag.dbg[4],padWbDiag.dbg[5],padWbDiag.dbg[6],padWbDiag.dbg[7]);
    const auto *ls = padDpuDiag.liveSnap;
    app("SWAP_LIVE: trans=%u pend=%u act=%u famCur=%u famPend=%u pendVal=%u fence=%u fMs=%u timed=%u fl=%#x/%#x valCnt=%u exit=%u actBits=%#x fTgt=%u fRet=%u\n",
        ls[0], ls[1], ls[2], ls[3], ls[4], ls[5], ls[6], ls[7], ls[8], ls[9], ls[10], ls[11], ls[12], ls[13], ls[14], ls[15]);
    if (padDpuDiag.clearCount) {
        const auto *cs = padDpuDiag.clearSnap;
        app("CLEAR_SNAP(%u): trans=%u pend=%u act=%u famCur=%u famPend=%u pendVal=%u fence=%u fMs=%u timed=%u fl=%#x/%#x valCnt=%u exit=%u actBits=%#x fTgt=%u fRet=%u\n",
            padDpuDiag.clearCount,
            cs[0], cs[1], cs[2], cs[3], cs[4], cs[5], cs[6], cs[7], cs[8], cs[9], cs[10], cs[11], cs[12], cs[13], cs[14], cs[15]);
    }
    app("PIX: stride=%u len=%u y100=%#x y500=%#x y1059=%#x y1060=%#x y1500=%#x y2050=%#x x500y1500=%#x x2500y1500=%#x\n",
        padDpuDiag.pixMeta[2], padDpuDiag.pixMeta[3],
        padDpuDiag.pixels[0], padDpuDiag.pixels[1], padDpuDiag.pixels[2], padDpuDiag.pixels[3],
        padDpuDiag.pixels[4], padDpuDiag.pixels[5], padDpuDiag.pixels[6], padDpuDiag.pixels[7]);
    if (padDpuDiag.valid) {
        app("BOOT_CTL: L=(%#x,%#x,%#x,%#x) E=(%#x,%#x,%#x,%#x) E2=(%#x,%#x,%#x,%#x) E3=(%#x,%#x,%#x,%#x) top=%#x m3d=%#x dsc=%#x intf=%#x fp=%#x\n",
            padDpuDiag.ctl[0], padDpuDiag.ctl[1], padDpuDiag.ctl[2], padDpuDiag.ctl[3],
            padDpuDiag.ctl[6], padDpuDiag.ctl[7], padDpuDiag.ctl[8], padDpuDiag.ctl[9],
            padDpuDiag.ctl[10], padDpuDiag.ctl[11], padDpuDiag.ctl[12], padDpuDiag.ctl[13],
            padDpuDiag.ctl[14], padDpuDiag.ctl[15], padDpuDiag.ctl[16], padDpuDiag.ctl[17],
            padDpuDiag.ctl[4], padDpuDiag.ctl[20], padDpuDiag.ctl[21], padDpuDiag.ctl[22], padDpuDiag.ctl[23]);
        for (unsigned i = 0; i < 4; ++i) {
            const auto *v = padDpuDiag.vig[i];
            app("BOOT_VIG%u: sz=%#x sxy=%#x osz=%#x oxy=%#x adr=%#x str=%u fmt=%#x pat=%#x op=%#x pe=(%#x,%#x,%#x)\n",
                i, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11]);
        }
        for (unsigned i = 0; i < 4; ++i) {
            const auto *m = padDpuDiag.lm[i];
            app("BOOT_LM%u: op=%#x osz=%#x b0=%#x b1=%#x b3=(%#x,%#x) b4=(%#x,%#x)\n",
                i, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7]);
        }
    }
    app("LIVE_CTL: L=(%#x,%#x,%#x,%#x) E=(%#x,%#x,%#x,%#x) E2=(%#x,%#x,%#x,%#x) E3=(%#x,%#x,%#x,%#x) E4=(%#x,%#x,%#x,%#x) fl=%#x fp=%#x intf=%#x dsc=%#x\n",
        rd(0x16000), rd(0x16004), rd(0x16008), rd(0x1600c),
        rd(0x16040), rd(0x16044), rd(0x16048), rd(0x1604c),
        rd(0x16070), rd(0x16074), rd(0x16078), rd(0x1607c),
        rd(0x160a0), rd(0x160a4), rd(0x160a8), rd(0x160ac),
        rd(0x160b8), rd(0x160bc), rd(0x160c0), rd(0x160c4),
        rd(0x16018), rd(0x160fc), rd(0x160f4), rd(0x160e8));
    // The Pineapple SSPP provides a worst-row value and an aggregate
    // over the selected vertical range. Read only when explicitly queried.
    unsigned mask=0, worst[4]={}, total[4]={};
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned p = 0x5000 + 0x2000 * i;
        const uint32_t ctrl=rd(p+0x44);
        if ((ctrl&(1u<<24)) && (rd(p+0x38)&1u)) {
            mask|=1u<<i;
            worst[i]=rd(p+0x80)&0xffff;
            total[i]=rd(p+0x84);
        }
        app("LIVE_VIG%u: sz=%#x sxy=%#x osz=%#x oxy=%#x adr=%#x src2=%#x str=%u/%u fmt=%#x pat=%#x op=%#x uctl=%#x fcfg=%#x uerr=%#x pe=(%#x,%#x) qop=%#x\n",
            i, rd(p), rd(p+8), rd(p+0xc), rd(p+0x10), rd(p+0x14), rd(p+0x1c), rd(p+0x24), rd(p+0x28), rd(p+0x30), rd(p+0x34), rd(p+0x38),
            ctrl, rd(p+0x48), rd(p+0x138), rd(p+0x100), rd(p+0x108), rd(p+0xa04));
    }
    app("UBWC_TRAFFIC: mask=%#x worst=%u/%u/%u/%u total=%u/%u/%u/%u\n",
        mask,worst[0],worst[1],worst[2],worst[3],total[0],total[1],total[2],total[3]);
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned d = 0x25000 + 0x2000 * i;
        app("LIVE_DMA%u: sz=%#x sxy=%#x osz=%#x oxy=%#x adr=%#x str=%u fmt=%#x pat=%#x op=%#x clk=%#x\n",
            i, rd(d), rd(d+8), rd(d+0xc), rd(d+0x10), rd(d+0x14), rd(d+0x24), rd(d+0x30), rd(d+0x34), rd(d+0x38), rd(d+0x330));
    }
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned m = 0x45000 + 0x1000 * i;
        app("LIVE_LM%u: op=%#x osz=%#x b0=%#x b1=%#x b3=(%#x,%#x) b4=(%#x,%#x)\n",
            i, rd(m), rd(m+4), rd(m+8), rd(m+0x10), rd(m+0x68), rd(m+0x6c), rd(m+0x80), rd(m+0x84));
    }
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned itf = 0x36000 + 0x1000 * i;
        app("LIVE_INTF%u: en=%#x cfg=%#x hsync=%#x vper=%u fc=%u lc=%#x underrun=%u fetch=%u\n",
            i + 1, rd(itf), rd(itf+4), rd(itf+8), rd(itf+0xc), rd(itf+0xac), rd(itf+0xb0), rd(itf+0x268),rd(itf+0x170));
    }
    return 1;
}
