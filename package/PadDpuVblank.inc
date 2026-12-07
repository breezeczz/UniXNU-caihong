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
extern "C" int opd2404_panel_active_hz;
extern "C" int opd2404_panel_auto_hz;
extern "C" uint32_t opd2404_panel_hz_switches;
extern "C" uint32_t native_ufs_dpu_live(unsigned) __attribute__((weak_import));
extern "C" int opd2404_panel_set_hz(int hz);
extern "C" volatile uint32_t native_legacy_swapstat[16];
extern "C" volatile uint32_t native_legacy_direct[14];
extern "C" unsigned opd2404_display_queue_events[3];
extern "C" uint32_t opd2404_flip_stats[5];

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
    IOCommandGate *hzGate;
    OSObject *hzDisplay;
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

extern "C" int opd2404_panel_set_hz(int hz)
{
    if (hz != 0 && hz != 60 && hz != 120) return -1;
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
    const IOReturn rc = gate->runCommand(reinterpret_cast<void *>(uintptr_t(unsigned(hz))));
    gate->release();
    display->release();
    return rc == kIOReturnSuccess ? 0 : -3;
}

extern "C" int opd2404_dpu_regs_report(char *buf, size_t size)
{
    if (!buf || size < 64) return 0;
    volatile uint32_t *r = padVblank.regs;
    if (!r) {
        snprintf(buf, size, "dpu_regs: unmapped\n");
        return 1;
    }
    auto rd = [&](unsigned off) -> uint32_t { return r[off / 4]; };
    size_t n = 0;
    auto app = [&](const char *fmt, ...) __attribute__((format(printf, 2, 3))) {
        if (n + 1 >= size) return;
        va_list ap;
        va_start(ap, fmt);
        int w = vsnprintf(buf + n, size - n, fmt, ap);
        va_end(ap);
        if (w > 0) n += (size_t(w) < size - n) ? size_t(w) : (size - n - 1);
    };
    const uint32_t st = &native_ufs_dpu_state ? native_ufs_dpu_state : 0u;
    const uint32_t sctlr = &native_ufs_dpu_live ? native_ufs_dpu_live(0) : 0xffffffffu;
    const uint32_t fsr = &native_ufs_dpu_live ? native_ufs_dpu_live(1) : 0xffffffffu;
    app("SMMU: state=%#x sctlr=%#x fsr=%#x boot_underrun=(%u,%u)\n",
        st, sctlr, fsr, padDpuDiag.bootUnderrun[0], padDpuDiag.bootUnderrun[1]);
    app("SWAP_STAT: val=%u kick=%u busy=%u notrdy=%u unval=%u fwait=%u ret=%u maxval=%u | qev=(tm=%u clr=%u cnt=%u) flip=(st=%u sub=%u lat=%u late=%u) dir_fwait=(cnt=%u slow=%u) rescue=(stale=%u retfail=%u unval=%u:%#x/%#x/%#x)\n",
        native_legacy_swapstat[0], native_legacy_swapstat[1], native_legacy_swapstat[2],
        native_legacy_swapstat[3], native_legacy_swapstat[4], native_legacy_swapstat[6],
        native_legacy_swapstat[11], native_legacy_swapstat[15],
        opd2404_display_queue_events[0], opd2404_display_queue_events[1], opd2404_display_queue_events[2],
        opd2404_flip_stats[0], opd2404_flip_stats[1], opd2404_flip_stats[2], opd2404_flip_stats[3],
        native_legacy_direct[9], native_legacy_direct[12],
        padDpuDiag.staleTransRescued, padDpuDiag.retireFailCount, padDpuDiag.unvalReqCount,
        padDpuDiag.unvalMeta[0], padDpuDiag.unvalMeta[1], padDpuDiag.unvalMeta[2]);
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
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned p = 0x5000 + 0x2000 * i;
        app("LIVE_VIG%u: sz=%#x sxy=%#x osz=%#x oxy=%#x adr=%#x str=%u fmt=%#x pat=%#x op=%#x qop=%#x qpi=%#x qps=%#x\n",
            i, rd(p), rd(p+8), rd(p+0xc), rd(p+0x10), rd(p+0x14), rd(p+0x24), rd(p+0x30), rd(p+0x34), rd(p+0x38), rd(p+0xa04), rd(p+0xa90), rd(p+0xa10));
    }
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
        app("LIVE_INTF%u: en=%#x cfg=%#x hsync=%#x vper=%u fc=%u lc=%#x underrun=%u\n",
            i + 1, rd(itf), rd(itf+4), rd(itf+8), rd(itf+0xc), rd(itf+0xac), rd(itf+0xb0), rd(itf+0x268));
    }
    return 1;
}
