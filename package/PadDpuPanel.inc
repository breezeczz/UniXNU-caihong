// SPDX-License-Identifier: BSD-2-Clause-Patent
// Part of NativeLegacyDisplay. All command and timing writes run under
// the display workloop. The second DSI host is not an independent display.
bool padDcsAsleep = false;
bool padDeepAsleep = false;
bool padDsiAsleep = false;
unsigned padCabcMode = 0;
bool padChangingMode = false;
unsigned padAsyncConfirmTarget = 0;
unsigned padAsyncConfirmFrames = 0;
uint64_t padAutoResLastAbs = 0;
pad_timed_present::PeriodEstimator padPeriodByHz[7]{};

static unsigned padHzIndex(unsigned hz) {
    switch (hz) {
    case 30:  return 0;
    case 48:  return 1;
    case 50:  return 2;
    case 60:  return 3;
    case 90:  return 4;
    case 120: return 5;
    case 144: return 6;
    default:  return 5;
    }
}
void padAccountHzResidency(uint64_t nowAbs) {
    if (padAutoResLastAbs && nowAbs > padAutoResLastAbs && !padBlanked) {
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(nowAbs - padAutoResLastAbs, &ns);
        const unsigned idx = padHzIndex(padActivePanelHz ? padActivePanelHz : 120u);
        __atomic_fetch_add(&opd2404_panel_auto_stats[6u + idx], ns / 1000000ULL, __ATOMIC_RELAXED);
    }
    padAutoResLastAbs = nowAbs;
}

static const PadPanelTiming *padTiming(unsigned hz) {
    for (const auto &mode : padPanelModes) if (mode.hz == hz) return &mode;
    return nullptr;
}
static uint32_t padTimingId(unsigned hz) {
    return hz == 120 ? kDisplayTimingID : kDisplayTimingID + hz;
}
static bool padSameDcs(const PadDcsProgram &a, const PadDcsProgram &b) {
    return a.lowPower == b.lowPower && a.count == b.count &&
           !memcmp(a.packets, b.packets, a.count * sizeof(PadDcsPacket));
}

bool padSendDcs(const PadDcsProgram &program, uint32_t packetAddress=0) {
    if (!padDisplayBusLive() || !opd2404_dpu_dsi_live_fast()) return false;
    // SM8650 DSI embedded packets. The DMA completion bit
    // is W1C. Preserve interrupt enables, leave unrelated W1C status alone.
    const bool fromMemory=packetAddress!=0;
    if (fromMemory && (program.count!=1 || program.packets[0].type!=0x0a ||
                       program.packets[0].size!=128 || (packetAddress&4095))) return false;
    struct State { uint32_t ctrl, trigger, dma, len, tpg, schedule, offset, fifo, vbif; } saved[2];
    for (unsigned i = 0; i < 2; ++i) {
        volatile uint32_t *r = padDsiHost[i];
        if (!r || !(r[1] & 1u) || (r[2] & 2u) || (r[0x15c/4] & 7u)) return false;
        saved[i] = {r[1], r[0x84/4], r[0x3c/4], r[0x4c/4], r[0x15c/4], r[0x100/4],
                    r[0x48/4], r[0x50/4], r[0x1cc/4]};
    }
    auto ack = [](volatile uint32_t *r) {
        r[0x110/4] = (r[0x110/4] & 0xaaaaaaaaU) | 1u;
    };
    // Schedule command DMA at VFP line 1 while video mode is live (dsi_ctrl.c:1381-1394)
    // so interleaved DCS packets never contend with active pixels (DSI_STATUS bit 31).
    uint32_t sched = 0u;
    if ((saved[0].ctrl & 2u) && padDpu && (padRead(0x36000u) & 1u)) {
        if (const auto *m = padTiming(padActivePanelHz))
            sched = (1u << 28) | ((m->vpw + m->vbp + padHeight + 1u) & 0xffffu);
    }
    for (unsigned i = 0; i < 2; ++i) {
        volatile uint32_t *r = padDsiHost[i];
        if (r[2] & 0x80000000u) r[2] = 0x80000000u;
        r[1] = saved[i].ctrl | 4;
        r[0x84/4] = (saved[i].trigger & ~0xf000fu) | 4;
        r[0x104/4] = 0;
        r[0x100/4] = sched;
        r[0x3c/4] = (saved[i].dma & ~0xe5000000u) | (1u << 28) |
                     (program.lowPower ? (1u << 26) : 0u);
    }
    bool ok = true;
    for (unsigned n = 0; n < program.count && ok; ++n) {
        const auto &pkt = program.packets[n];
        const bool longWrite = pkt.type == 0x39;
        const uint32_t bytes = longWrite ? 4u + ((pkt.size + 3u) & ~3u) : 4u;
        const uint32_t hdr = (longWrite ? pkt.size : unsigned(pkt.data[0]) | (unsigned(pkt.data[1]) << 8)) |
                             (uint32_t(pkt.type) << 16) | (longWrite ? 0xc0000000u : 0x80000000u);
        for (unsigned i = 0; i < 2; ++i) {
            volatile uint32_t *r = padDsiHost[i];
            r[0x15c/4] = 0;
            r[0x1ec/4] = 1;
            __asm__ volatile("dsb sy" ::: "memory");
            IODelay(2);
            r[0x1ec/4] = 0;
            ack(r);
            if (fromMemory) {
                r[0x15c/4] = 0;
                r[0x50/4] = saved[i].fifo | (1u<<20) | (1u<<16);
                r[0x48/4] = packetAddress;
                r[0x4c/4] = sizeof(pad_dpu::dsc::Packet);
                r[0x1cc/4] = saved[i].vbif | 7;
                continue;
            }
            r[0x15c/4] = 0x30006;
            r[0x17c/4] = hdr;
            for (unsigned b = 0; longWrite && b < pkt.size; b += 4) {
                uint32_t w = UINT32_MAX;
                memcpy(&w, pkt.data + b, pkt.size-b < 4u ? pkt.size-b : 4u);
                r[0x17c/4] = w;
            }
            if (bytes & 4u) r[0x17c/4] = 0;
            r[0x4c/4] = bytes;
        }
        __asm__ volatile("dsb sy" ::: "memory");
        padDsiHost[1][0x90/4] = 1;
        padDsiHost[0][0x90/4] = 1;
        __asm__ volatile("dsb sy" ::: "memory");
        const uint64_t start = mach_absolute_time();
        uint32_t done = 0;
        do {
            for (unsigned i = 0; i < 2; ++i)
                if (padDsiHost[i][0x110/4] & 1u) done |= (1u << i);
            if (done == 3u) break;
            uint64_t ns = 0;
            absolutetime_to_nanoseconds(mach_absolute_time() - start, &ns);
            if (ns > 10000000ULL + 2000000000ULL / (padActivePanelHz ? padActivePanelHz : 30u)) break;
            if (ns < 150000ULL) IODelay(10); else IOSleep(1);
        } while (true);
        for (unsigned i = 0; i < 2; ++i) {
            auto *r = padDsiHost[i];
            if (done & (1u << i)) ack(r);
            padPanelDiag.ack[i] = r[0x68/4];
            padPanelDiag.intStatus[i] = r[0x110/4];
        }
        if (done != 3u) {
            padPanelDiag.failedPacket = (n << 8) | (3u ^ done);
            ++padPanelDiag.txErrors;
            ok = false;
        } else {
            ++padPanelDiag.txPackets;
            if (pkt.delayMs) IOSleep(pkt.delayMs);
        }
    }
    for (unsigned i = 0; i < 2; ++i) {
        auto *r = padDsiHost[i];
        if (ok) {
            for (unsigned t = 0; t < 200u && (r[2] & 0x3u); ++t) IODelay(10);
        }
        // Disable TPG before pulsing FIFO reset (dsi_ctrl_hw_cmn_reset_cmd_fifo:1000-1004).
        r[0x15c/4] = saved[i].tpg;
        r[0x1ec/4] = 1;
        __asm__ volatile("dsb sy" ::: "memory");
        IODelay(2);
        r[0x1ec/4] = 0;
        if (fromMemory) {
            r[0x1cc/4] = saved[i].vbif;
            r[0x48/4] = saved[i].offset;
            r[0x50/4] = saved[i].fifo;
        }
        r[0x4c/4] = saved[i].len;
        r[0x3c/4] = saved[i].dma;
        r[0x104/4] = 0;
        r[0x100/4] = saved[i].schedule;
        r[0x84/4] = saved[i].trigger;
        r[1] = saved[i].ctrl;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    return ok;
}

// Program DSI0/1 active timing registers directly while DSI video engine is OFF
// (DSI_TIMING_DB_MODE=0, matching dsi_ctrl_hw_cmn_video_mode_setup) so Frame 0
// immediately uses the exact target Hz (e.g. 144 Hz) with zero 120/144 Hz mismatch.
void padApplyDsiTimingDirect(const PadPanelTiming &m) {
    if (!padDisplayBusLive() || !opd2404_dpu_dsi_live_fast()) return;
    const unsigned line = m.line(), lines = m.lines(), first = m.hpw + m.hbp;
    for (unsigned i = 0; i < 2; ++i) {
        auto *r = padDsiHost[i];
        if (!r) continue;
        r[0x1e8 / 4] = 0u;
        __asm__ volatile("dsb sy" ::: "memory");
        r[0x24 / 4] = ((first + 500u) << 16) | first;
        r[0x30 / 4] = m.hpw << 16;
        r[0x2c / 4] = ((lines - 1u) << 16) | (line - 1u);
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

// Only the horizontal blanking changes the 144 Hz transport clock count.
// 1500 DSC pixels per link occupy 500 byte-clock periods at 8 bits/pixel.
void padApplyPeriods(const PadPanelTiming &m) {
    if (!padDisplayBusLive() || !opd2404_dpu_dsi_live_fast()) return;
    padLayoutQueued=padLayoutLatched=false;
    unsigned line = m.line(), lines = m.lines(), first = m.hpw + m.hbp;
    unsigned vstart = m.vpw + m.vbp, vend = vstart + padHeight;
    for (unsigned i = 0; i < 2; ++i) {
        auto *r = padDsiHost[i];
        const unsigned base = 0x36000 + i * 0x1000;
        r[0x1e8/4] = 1;
        __asm__ volatile("dsb sy" ::: "memory");
        if ((r[0x2c/4] & 0xffffu) != line - 1u || (padRead(base+8) >> 16) != line) {
            const unsigned oldFirst = padRead(base + 0x3c) & 0xffffu;
            r[0x24/4] = ((first + 500u) << 16) | first;
            r[0x30/4] = m.hpw << 16;
            padWrite(base+8, (line << 16) | m.hpw);
            padWrite(base+0x14, line * m.vpw);
            padWrite(base+0x1c, line * vstart);
            padWrite(base+0x24, line * vend - 1);
            padWrite(base+0x3c, ((first + 499u) << 16) | first);
            // Preserve the firmware-selected compression and widebus widths.
            const unsigned offsets[] = {0x40u, 0x64u, 0x68u};
            for (unsigned off : offsets) {
                const unsigned h = padRead(base + off);
                if (h && (h & 0xffffu) == oldFirst)
                    padWrite(base + off, h + (first - oldFirst) * 0x10001u);
            }
        }
        // SM8650 SDE_FEATURE_DELAY_PRG_FETCH: 25 lines before VSYNC
        // plus one line of delay. With a long VFP the firmware's fixed
        // first-porch trigger would start the next fetch far too early.
        padWrite(base+0x170, m.fetchStart());
        r[0x2c/4] = ((lines - 1u) << 16) | (line - 1u);
        r[0x1e4/4] = 1;
        padWrite(base+0xc, line * lines);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    padWrite(0x16110, 6);
    __asm__ volatile("dsb sy" ::: "memory");
    padWrite(0x16018, 1u << 31);
    __asm__ volatile("dsb sy" ::: "memory");
}

// Verify mode programming on both links. Use the measured counters rather
// than assuming the CTL write took effect when the bus accepted it.
bool padConfirmPeriods(const PadPanelTiming &mode) {
    // The shadow VSYNC_PERIOD can read back immediately while the
    // old frame is still being scanned. Discard both the pending frame
    // and its successor on each half before measuring the new period.
    uint32_t last[2] = {padRead(0x360ac), padRead(0x370ac)};
    unsigned skipped[2] = {}, frames[2] = {};
    uint64_t edge[2] = {}, span[2] = {};
    const uint64_t start = mach_absolute_time();
    const uint64_t timeout = 100000000ULL + 11000000000ULL / mode.hz;
    for (;;) {
        const uint64_t now = mach_absolute_time();
        const bool flushed = !(padRead(0x16018) & (1u << 31));
        for (unsigned i = 0; i < 2; ++i) {
            const unsigned base = 0x36000 + i*0x1000;
            const unsigned fc = padRead(base + 0xac);
            if (last[i] == fc) continue;
            const unsigned delta = fc - last[i];
            last[i] = fc;
            if (!flushed || (padRead(base+0xb0) & 0xffffu) > mode.lines()) {
                skipped[i] = frames[i] = 0;
                edge[i] = 0;
                continue;
            }
            if (skipped[i] < 2) { ++skipped[i]; continue; }
            if (!edge[i]) edge[i] = now;
            else {
                frames[i] += delta;
                absolutetime_to_nanoseconds(now - edge[i], &span[i]);
            }
        }
        if (frames[0] >= 5 && frames[1] >= 5) break;
        uint64_t elapsed = 0;
        absolutetime_to_nanoseconds(now-start, &elapsed);
        if (elapsed > timeout) { padPanelDiag.failure = 1; return false; }
        IOSleep(1);
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (!span[i]) return false;
        const uint32_t rate = unsigned((frames[i]*1000000000000ULL + span[i]/2) / span[i]);
        padPanelDiag.measuredMilliHz[i] = rate;
        if (rate < mode.hz * 900 || rate > mode.hz * 1100) {
            padPanelDiag.failure = 2 + i;
            padPanelDiag.failedRate = rate;
            return false;
        }
        if (padDsiHost[i][0x2c/4] != (((mode.lines()-1) << 16) | (mode.line()-1)) ||
            padRead(0x3600c + i * 0x1000) != mode.line()*mode.lines() ||
            padRead(0x36170 + i * 0x1000) != mode.fetchStart()) {
            padPanelDiag.failure = 4 + i;
            return false;
        }
    }
    return true;
}

void padUpdateRefresh(unsigned hz, bool notifyRefreshProperties = true) {
    const uint64_t now = mach_absolute_time();
    padAccountHzResidency(now);
    const unsigned oldIdx = padHzIndex(padActivePanelHz ? padActivePanelHz : 120u);
    const unsigned newIdx = padHzIndex(hz);
    padPeriodByHz[oldIdx] = padPeriodEst;
    padActivePanelHz = hz;
    padPeriodEst = padPeriodByHz[newIdx];
    __atomic_store_n(&opd2404_display_pacing[8], padPeriodEst.measured, __ATOMIC_RELAXED);
    padLastHwVblankAbs = 0;
    if (notifyRefreshProperties) {
        padLastNotify = padLastHwNotify = 0;
    }
    __atomic_store_n(&opd2404_panel_active_hz, int(hz), __ATOMIC_RELEASE);
    if (vsyncTimer) {
        vsyncHz = hz;
        nanoseconds_to_absolutetime(1000000000ULL / hz, &vsyncInterval);
        vsyncNext = now + vsyncInterval;
        if (vsyncArmed) vsyncTimer->wakeAtTime(vsyncNext);
    }
    if (notifyRefreshProperties) {
        setProperty("DPTimingModeId", padTimingId(hz), 32);
        native_legacy_set_refresh_properties(this);
    }
}

void padVerifyAsyncHz() {
    if (!padAsyncConfirmTarget || !padAsyncConfirmFrames) return;
    if (!padDsiHost[0] || !padDsiHost[1] || !padDpu || padBlanked || padDcsAsleep ||
        !padDisplayBusLive() || !opd2404_dpu_dsi_live_fast()) {
        padAsyncConfirmTarget = 0;
        padAsyncConfirmFrames = 0;
        return;
    }
    if (--padAsyncConfirmFrames > 0) return;
    const auto *m = padTiming(padAsyncConfirmTarget);
    padAsyncConfirmTarget = 0;
    if (!m || m->hz != padActivePanelHz) return;
    const uint32_t wantTotal = ((m->lines() - 1u) << 16) | (m->line() - 1u);
    const uint32_t wantPeriod = m->line() * m->lines();
    const uint32_t wantFetch = m->fetchStart();
    for (unsigned i = 0; i < 2; ++i) {
        if (padDsiHost[i][0x2c / 4] != wantTotal ||
            padRead(0x3600c + i * 0x1000) != wantPeriod ||
            padRead(0x36170 + i * 0x1000) != wantFetch) {
            __atomic_fetch_add(&opd2404_panel_auto_stats[4], 1ULL, __ATOMIC_RELAXED);
            padApplyPeriods(*m);
            break;
        }
    }
}

// Zero-stall ProMotion DFPS switch: never calls padConfirmPeriods() (which slept 58-233 ms
// inside the display IOWorkLoop) and never mutates IOMFBDisplayRefresh / DPTimingModeId.
// Group A (120 <-> 60 <-> 30 Hz) is VFP-only with zero DCS packets (< 15 us hold time).
// reason: 1=up(input/swap), 2=down(idle), 3=video_lock.
IOReturn padSwitchPanelHzAsync(unsigned targetHz, unsigned reason) {
    const auto *m = padTiming(targetHz), *old = padTiming(padActivePanelHz);
    if (!m || !old) return kIOReturnBadArgument;
    if (!padDsiHost[0] || !padDsiHost[1] || !padDpu || padBlanked || padDcsAsleep || padDeepAsleep ||
        opd2404_panel_mode[1] != 120u) return kIOReturnNotReady;
    if (m == old) return kIOReturnSuccess;
    if (padChangingMode || padWbArmed || padWbBusy || padPending) return kIOReturnBusy;
    if (padRead(0x16018) & (padLastFlushMask | (1u << 31))) return kIOReturnBusy;
    const uint64_t t0 = mach_absolute_time();
    const bool changeCmd = !padSameDcs(m->select, old->select);
    if (changeCmd) {
        padChangingMode = true;
        const bool ok = padSendDcs(m->select);
        padChangingMode = false;
        if (!ok) {
            __atomic_fetch_add(&opd2404_panel_auto_stats[4], 1ULL, __ATOMIC_RELAXED);
            return kIOReturnIOError;
        }
    }
    padApplyPeriods(*m);
    padUpdateRefresh(targetHz, /*notifyRefreshProperties=*/false);
    padAsyncConfirmTarget = targetHz;
    padAsyncConfirmFrames = 2u;
    __atomic_fetch_add(&opd2404_panel_hz_switches, 1u, __ATOMIC_RELAXED);
    if (reason == 1u) __atomic_fetch_add(&opd2404_panel_auto_stats[0], 1ULL, __ATOMIC_RELAXED);
    else if (reason == 2u) __atomic_fetch_add(&opd2404_panel_auto_stats[1], 1ULL, __ATOMIC_RELAXED);
    else if (reason == 3u) __atomic_fetch_add(&opd2404_panel_auto_stats[2], 1ULL, __ATOMIC_RELAXED);
    padUpdateDpuPerf(false);
    uint64_t holdNs = 0;
    absolutetime_to_nanoseconds(mach_absolute_time() - t0, &holdNs);
    const uint64_t holdUs = holdNs / 1000ULL;
    uint64_t prevMax = __atomic_load_n(&opd2404_panel_auto_stats[3], __ATOMIC_RELAXED);
    while (holdUs > prevMax &&
           !__atomic_compare_exchange_n(&opd2404_panel_auto_stats[3], &prevMax, holdUs, false,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
    return kIOReturnSuccess;
}

IOReturn padSwitchPanelHz(unsigned targetHz) {
    const auto *m = padTiming(targetHz), *old = padTiming(padActivePanelHz);
    if (!m || !old) return kIOReturnBadArgument;
    if (!padDsiHost[0] || !padDsiHost[1] || !padDpu || padBlanked || padDcsAsleep ||
        opd2404_panel_mode[1] != 120u) return kIOReturnNotReady;
    if (m == old) return kIOReturnSuccess;
    if (padChangingMode || padWbArmed || padWbBusy) return kIOReturnBusy;
    // The workloop owns the pending request. Waiting for the software
    // timer here would deadlock it. Observe both hardware latch edges,
    // leave the old slot pinned and let padLatch retire it after the
    // command gate reopens. This also covers the first wake animation.
    const auto drained = [&]() {
        return !(padRead(0x16018) & (padLastFlushMask | (1u<<31))) &&
               (!padPending || (padRead(0x360ac) != padFrame[0] && padRead(0x370ac) != padFrame[1]));
    };
    if (!drained()) {
        ++padPanelDiag.modeWaits;
        const uint64_t end=nowUs()+2*1000000u/old->hz+3000;
        do { IOSleep(1); } while (!drained() && nowUs()<end);
        if (!drained()) { ++padPanelDiag.modeTimeouts; return kIOReturnBusy; }
    }
    padChangingMode = true;
    const bool changeCmd = !padSameDcs(m->select, old->select);
    bool ok = !changeCmd || padSendDcs(m->select);
    if (ok) {
        padApplyPeriods(*m);
        ok = padConfirmPeriods(*m);
    }
    if (!ok) {
        ++padPanelDiag.rollback;
        const bool restored = !changeCmd || padSendDcs(old->select);
        padApplyPeriods(*old);
        if (!padConfirmPeriods(*old) || !restored) ++padPanelDiag.rollbackFailures;
    } else {
        padUpdateRefresh(targetHz);
        __atomic_fetch_add(&opd2404_panel_hz_switches, 1u, __ATOMIC_RELAXED);
        padUpdateDpuPerf(false);
    }
    padChangingMode = false;
    if (padPending && padTimer) padTimer->setTimeoutUS(1);
    return ok ? kIOReturnSuccess : kIOReturnIOError;
}

bool padPublishPreferred(OSObject *timing) {
    OSArray *a = OSArray::withCapacity(1);
    bool ok = a && a->setObject(timing) && setProperty("PreferredTimingElements", a);
    OSSafeReleaseNULL(a);
    return ok;
}

bool padPublishPanelTimings(OSArray *list, OSArray *colors, const uint8_t *base,
                            uint32_t width, uint32_t height, unsigned preferred) {
    if (!padDsiHost[0] || !padDsiHost[1] || width != padWidth || height != padHeight) return true;
    for (const auto &m : padPanelModes) {
        if (m.hz == preferred) continue;
        uint8_t data[80];
        memcpy(data, base, sizeof(data));
        const uint32_t hz = m.hz << 16;
        const uint32_t clock = (width + 160u) * (height + 23u) * m.hz;
        memcpy(data + 56, &hz, 4);
        memcpy(data + 68, &clock, 4);
        auto *timing = native_legacy_ioav_timing(data, 2, 4);
        if (!timing) return false;
        auto *p = reinterpret_cast<uint8_t *>(timing);
        const uint64_t id = padTimingId(m.hz);
        const uint32_t score = 500u + m.hz;
        memcpy(p + kIOAVElementID, &id, 8);
        memcpy(p + kIOAVElementScore, &score, 4);
        native_legacy_ioav_timing_colors(timing, colors);
        bool ok = list->setObject(timing);
        timing->release();
        if (!ok) return false;
    }
    return true;
}
static IOReturn padEnsureInitAction(OSObject *owner, void *, void *, void *, void *) {
    return static_cast<NativeLegacyDisplay *>(owner)->padInitialize()
               ? kIOReturnSuccess : kIOReturnNotReady;
}
IOReturn padSelectTimingId(uint32_t id) {
    if (!padDsiHost[0] || !padDsiHost[1])
        return id == kDisplayTimingID ? kIOReturnSuccess : kIOReturnUnsupported;
    for (const auto &m : padPanelModes) {
        if (padTimingId(m.hz) != id) continue;
        if (m.hz == padActivePanelHz) return kIOReturnSuccess;
        // WindowServer may apply a persisted non-120 Hz mode (e.g. 144 Hz) via
        // setDigitalOutMode() during initial bringup before the first swap_submit
        // has lazily called padInitialize(). Bring up padHzGate on-demand so
        // IOMFBDisplay::update_framebuffer_locked() does not receive kIOReturnNotReady
        // and abort WindowServer in a boot crash loop.
        if (!padHzGate) {
            if (auto *loop = getWorkLoop())
                (void)loop->runAction(&NativeLegacyDisplay::padEnsureInitAction, this);
        }
        if (!padHzGate) return kIOReturnNotReady;
        return padHzGate->runCommand(reinterpret_cast<void *>(uintptr_t(m.hz)));
    }
    return kIOReturnBadArgument;
}

// Both interfaces share NT36532's reset. Leave firmware-owned regulator,
// PLL and PHY enables in place while clients (including DP) are active.
IOMemoryMap *padResetMap = nullptr, *padErrorMap[2] = {};
unsigned padBadSamples = 0, padResetAttempts = 0;
uint32_t padHealthFrames[2] = {};
unsigned padStalledSamples = 0;
uint32_t padSavedHostCtrl[2] = {};
IOTimerEventSource *padHealthTimer = nullptr;
bool padEsdArmed = false;

void padInitPanelMonitor(IOWorkLoop *loop) {
    if (!padDsiHost[0] || !padDsiHost[1] || padHealthTimer) return;
    for (unsigned i=0; i<2; ++i) padSavedHostCtrl[i] = padDsiHost[i][1];
    padResetMap = padMapWindow(0x0f185000, 0x1000, kIOMapInhibitCache);
    padErrorMap[0] = padMapWindow(0x0f156000, 0x1000, kIOMapInhibitCache);
    padErrorMap[1] = padMapWindow(0x0f12b000, 0x1000, kIOMapInhibitCache);
    if (padResetMap)
        padPanelDiag.resetCfg = reinterpret_cast<volatile uint32_t *>(padResetMap->getVirtualAddress())[0];
    padEsdArmed = padPanelError() == 0;
    padHealthTimer = IOTimerEventSource::timerEventSource(this, &NativeLegacyDisplay::padCheckPanel);
    if (!padHealthTimer) return;
    if (loop->addEventSource(padHealthTimer) != kIOReturnSuccess) {
        OSSafeReleaseNULL(padHealthTimer);
        return;
    }
    padHealthTimer->setTimeoutMS(1500);
}
void padStopPanelMonitor() {
    if (padHealthTimer) {
        padHealthTimer->cancelTimeout();
        getWorkLoop()->removeEventSource(padHealthTimer);
        OSSafeReleaseNULL(padHealthTimer);
    }
    OSSafeReleaseNULL(padErrorMap[0]);
    OSSafeReleaseNULL(padErrorMap[1]);
    OSSafeReleaseNULL(padResetMap);
}
unsigned padPanelError() const {
    unsigned flags = 0;
    for (unsigned i=0; i<2; ++i) {
        if (!padErrorMap[i]) return 4;
        auto *pin = reinterpret_cast<volatile uint32_t *>(padErrorMap[i]->getVirtualAddress());
        padPanelDiag.esdCfg[i] = pin[0];
        padPanelDiag.esdIo[i] = pin[1];
        if (pin[0] == UINT32_MAX || pin[1] == UINT32_MAX) return 4;
        flags |= (pin[1] & 1u) << i;
    }
    return flags;
}
bool padPulsePanelReset() {
    if (!padResetMap) return false;
    auto *pin = reinterpret_cast<volatile uint32_t *>(padResetMap->getVirtualAddress());
    // Only drive an already provisioned GPIO output. NT36532 shares its
    // touch controller, so never steal a mux or reconfigure rail GPIOs.
    if (!(pin[0] & (1u << 9)) || (pin[0] & (15u << 2))) return false;
    const uint32_t prev = pin[1] & ~2u;
    for (unsigned i=0; i<3; ++i) {
        pin[1] = prev | (padResetSequence[2*i] << 1);
        __asm__ volatile("dsb sy" ::: "memory");
        IOSleep(padResetSequence[2*i+1]);
    }
    return true;
}
bool padRestorePanel(bool reset) {
    const auto *mode = padTiming(padActivePanelHz);
    if (!mode || !padDsiHost[0] || !padDsiHost[1] || !padDisplayBusLive()) return false;
    if (reset) {
        // Stop INTF1/2 and DSI video engine cleanly into LP11 command mode BEFORE
        // hard-resetting NT36532. Calling padSendDcs(padDcsOn) while video mode is
        // still enabled schedules command DMA on VFP line 1 and permanently times out
        // if INTF/DSI is stalled, leaving the panel black after padPulsePanelReset().
        padWrite(0x36000u, 0u);
        padWrite(0x37000u, 0u);
        __asm__ volatile("dsb sy" ::: "memory");
        opd2404_dpu_dsi_set_video(false);
        if (!padPulsePanelReset()) return false;
        if (padDsc && padDsc->verified && !padDscRestore()) return false;
        if (!padSendDcs(padDcsOn)) return false;
        if (padDsc && padDsc->verified && !padDscSendPps()) return false;
        if (!padSameDcs(mode->select, padPanelModes[0].select) && !padSendDcs(mode->select)) return false;
        if (padCabcMode && padSetCabc(padCabcMode) != kIOReturnSuccess) return false;
        padApplyDsiTimingDirect(*mode);
        opd2404_dpu_dsi_set_video(true);
        padApplyPeriods(*mode);
        padWrite(0x36000u, 1u);
        __asm__ volatile("dsb sy" ::: "memory");
        if (!(padRead(0x37000u) & 1u)) padWrite(0x37000u, 1u);
        __asm__ volatile("dsb sy" ::: "memory");
    } else {
        for (unsigned i=0; i<2; ++i) {
            if ((padDsiHost[i][1] & 3u) != 3u) padDsiHost[i][1] = padSavedHostCtrl[i];
            if (!padRead(0x36000+i*0x1000)) padWrite(0x36000+i*0x1000, 1);
        }
        __asm__ volatile("dsb sy" ::: "memory");
        if (padDsc && padDsc->verified && !padDscRestore()) return false;
        if (!padSendDcs(padDcsOn)) return false;
        if (padDsc && padDsc->verified && !padDscSendPps()) return false;
        if (!padSameDcs(mode->select, padPanelModes[0].select) && !padSendDcs(mode->select)) return false;
        if (padCabcMode && padSetCabc(padCabcMode) != kIOReturnSuccess) return false;
        padApplyPeriods(*mode);
    }
    if (!padConfirmPeriods(*mode)) return false;
    ++padPanelDiag.reinit;
    padDcsAsleep = false;
    if (!padRestoreColor()) return false;
    padPeriodEst = {};
    padLastHwVblankAbs = 0;
    return true;
}
IOReturn padSetCabc(unsigned v) {
    if (v > 3u) return kIOReturnBadArgument;
    if (padBlanked || padDcsAsleep || !padDisplayBusLive() || !opd2404_dpu_dsi_live_fast())
        return kIOReturnNotReady;
    const PadDcsProgram *programs[] = {&padDcsCabcOff, &padDcsCabcUi, &padDcsCabcStillImage, &padDcsCabcVideo};
    if (!padSendDcs(*programs[v])) return kIOReturnIOError;
    padCabcMode = v;
    return kIOReturnSuccess;
}
bool padPanelStandby(bool sleep) {
    if (sleep == padDcsAsleep) return true;
    if (!padDsiHost[0] || !padDsiHost[1]) return false;
    if (sleep) {
        padAccountHzResidency(mach_absolute_time());
        padAsyncConfirmTarget = 0;
        padAsyncConfirmFrames = 0;
        if (padVblankSource && padVblank.lock) {
            const auto st = IOSimpleLockLockDisableInterrupt(padVblank.lock);
            padSetVblankLocked(false);
            padSetUnderrunIrqLocked(padIntfUnderrun[1] | padIntfUnderrun[2], false);
            IOSimpleLockUnlockEnableInterrupt(padVblank.lock, st);
        }
        const bool wantDeep = __atomic_load_n(&opd2404_dpu_deep_sleep_enable, __ATOMIC_ACQUIRE) != 0;
        const bool willCollapse = wantDeep && (opd2404_dpu_power_refmask() & ~OPD2404_DPU_CLIENT_INTERNAL) == 0u;
        if (wantDeep) {
            // Stop video timing & DSI video engine before panel-off DCS (dsi_display.c:9715-9743)
            // so padDcsOff transmits in idle LP11 with zero active-video contention.
            padWrite(0x36000u, 0u);
            padWrite(0x37000u, 0u);
            __asm__ volatile("dsb sy" ::: "memory");
            opd2404_dpu_dsi_set_video(false);
            (void)padSendDcs(padDcsOff);
            if (willCollapse) padSuspendIrqs(true);
            IOSleep(2);
            opd2404_dpu_dsi_power_off();
            padDsiAsleep = true;
        } else if (!padSendDcs(padDcsOff)) {
            (void)padRestorePanel(false);
            if (padVblankSource && padVblank.lock) {
                const auto st = IOSimpleLockLockDisableInterrupt(padVblank.lock);
                padSetUnderrunIrqLocked(padIntfUnderrun[1] | padIntfUnderrun[2], true);
                IOSimpleLockUnlockEnableInterrupt(padVblank.lock, st);
            }
            return false;
        }
        padDcsAsleep = true;
        (void)opd2404_dpu_power_ref(OPD2404_DPU_CLIENT_INTERNAL, false);
        padDeepAsleep = willCollapse && !opd2404_dpu_bus_live();
        if (willCollapse && !padDeepAsleep) padSuspendIrqs(false);
        ++padPanelDiag.standby;
    } else {
        if (padDeepAsleep || padDsiAsleep || !opd2404_dpu_bus_live()) {
            if (!padColdBringup(true)) {
                IOLog("OPD2404 DPU: padColdBringup attempt 1 failed (fail=%u pkt=%#x), retrying once\n",
                      padPanelDiag.failure, padPanelDiag.failedPacket);
                opd2404_dpu_dsi_power_off();
                IOSleep(10);
                if (!padColdBringup(true)) return false;
            }
        } else {
            (void)opd2404_dpu_power_ref(OPD2404_DPU_CLIENT_INTERNAL, true);
            if (!padRestorePanel(false) && !padRestorePanel(true)) return false;
            if (padVblankSource && padVblank.lock) {
                const auto st = IOSimpleLockLockDisableInterrupt(padVblank.lock);
                padSetUnderrunIrqLocked(padIntfUnderrun[1] | padIntfUnderrun[2], true);
                IOSimpleLockUnlockEnableInterrupt(padVblank.lock, st);
            }
        }
        padDeepAsleep = false;
        padDsiAsleep = false;
        padUpdateDpuPerf(false);
        ++padPanelDiag.resume;
    }
    return true;
}
static void padCheckPanel(OSObject *owner, IOTimerEventSource *timer) {
    auto *d = static_cast<NativeLegacyDisplay *>(owner);
    if (!timer || d->padHealthTimer != timer) return;
    if (d->padWbMemory && !d->padWbBusy && !d->padChangingMode && !d->padDcsAsleep &&
        nowUs() - d->padWbLastUse > 5000000)
        d->padWbRelease();
    if (!d->padWbBusy && !d->padWbArmed && !d->padBlanked && !d->padChangingMode &&
        !d->padDcsAsleep && !d->padDeepAsleep && d->padQualified && d->padDisplayBusLive()) {
        d->padAccountHzResidency(mach_absolute_time());
        d->padVerifyAsyncHz();
        d->padUpdateDpuPerf(false);
        const unsigned err = d->padPanelError();
        padPanelDiag.esdFlags = err;
        if (!err) d->padEsdArmed = true;
        const bool inputPins = ((padPanelDiag.esdCfg[0] | padPanelDiag.esdCfg[1]) & ((15u<<2) | (1u<<9))) == 0;
        if (inputPins && d->padEsdArmed && err > 0 && err < 4) ++d->padBadSamples;
        else d->padBadSamples = 0;
        // Some firmware revisions leave the two error pins multiplexed.
        // Observe both free-running video interfaces even on a static
        // desktop, where a stopped link cannot trigger latch timeouts.
        bool stopped=false;
        for (unsigned i=0; i<2; ++i) {
            const uint32_t fc=d->padRead(0x360ac+i*0x1000);
            stopped |= (d->padHealthFrames[i] && fc==d->padHealthFrames[i]) ||
                       !(d->padRead(0x36000+i*0x1000)&1u);
            d->padHealthFrames[i]=fc;
        }
        d->padStalledSamples=stopped ? d->padStalledSamples+1 : 0;
        const bool stalled = d->padPending && d->padRecoveryStage>=3u;
        if (!d->padBadSamples && !stopped && !stalled) d->padResetAttempts=0;
        if ((d->padBadSamples >= 3 || d->padStalledSamples>=2 || stalled) && d->padResetAttempts < 2u) {
            const unsigned reason = stalled ? 3u : (d->padStalledSamples >= 2 ? 2u : 1u);
            ++d->padResetAttempts;
            d->padBadSamples = 0;
            d->padStalledSamples = 0;
            ++padPanelDiag.esd;
            IOLog("OPD2404 DPU: panel recovery attempt=%u reason=%u hz=%u fl=%#x fc=%u/%u\n",
                  d->padResetAttempts, reason, d->padActivePanelHz,
                  d->padRead(0x16018u), d->padRead(0x360acu), d->padRead(0x370acu));
            if (native_ufs_dpu_step) {
                native_ufs_dpu_step(40u + reason, d->padActivePanelHz, d->padRead(0x360acu),
                                    d->padRead(0x360b0u) & 0xffffu, d->padRead(0x16018u),
                                    d->padRead(0x1014u), padPanelDiag.failedPacket);
            }
            bool recovered = d->padRestorePanel(true);
            bool usedCold = false;
            if (!recovered) {
                IOLog("OPD2404 DPU: padRestorePanel failed (pkt=%#x fail=%u), escalating to padColdBringup\n",
                      padPanelDiag.failedPacket, padPanelDiag.failure);
                opd2404_dpu_dsi_power_off();
                IOSleep(5);
                recovered = d->padColdBringup(true);
                usedCold = recovered;
            }
            if (recovered) {
                __atomic_store_n(&opd2404_dpu_unrecovered_fail, 0u, __ATOMIC_RELEASE);
                if (stalled) {
                    if (usedCold && d->padPending) {
                        // Cold bringup reset pipes to splash; retire the stalled swap so
                        // WindowServer immediately presents a fresh frame onto clean pipes.
                        const auto *req = d->padPending;
                        d->padPending = nullptr;
                        d->padWatchLatch(true);
                        d->pendingSlot = d->shownSlot = -1;
                        d->padPendingSlot1 = d->padShownSlot1 = -1;
                        d->padDropExtraLayers();
                        d->padCurActive[0] = d->padCurActive[1] = false;
                        d->padNextActive[0] = d->padNextActive[1] = false;
                        d->padSyncValidatedState();
                        d->padRecoveryStage = 0u;
                        __atomic_store_n(&opd2404_dpu_stuck_since_cnt, 0ULL, __ATOMIC_RELEASE);
                        d->finishTransfer(req, true);
                    } else {
                        d->padRecoveryStage = 4u;
                        d->padWrite(0x16018, d->padLastFlushMask);
                        __asm__ volatile("dsb sy" ::: "memory");
                        d->padTimer->setTimeoutUS(200);
                    }
                }
                d->padArmVblank();
            } else {
                ++padPanelDiag.esdFailures;
                __atomic_store_n(&opd2404_dpu_unrecovered_fail, 1u, __ATOMIC_RELEASE);
                IOLog("OPD2404 DPU: panel recovery FAILED (fail=%u pkt=%#x)\n",
                      padPanelDiag.failure, padPanelDiag.failedPacket);
                if (native_ufs_dpu_step) {
                    native_ufs_dpu_step(49u, d->padActivePanelHz, d->padRead(0x360acu),
                                        padPanelDiag.failure, d->padRead(0x16018u),
                                        d->padRead(0x1014u), padPanelDiag.failedPacket);
                }
            }
        }
    } else {
        d->padStalledSamples=0;
        d->padHealthFrames[0]=d->padHealthFrames[1]=0;
    }
    timer->setTimeoutMS(d->padBlanked ? 5000 : 1500);
}
