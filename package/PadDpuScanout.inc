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
bool padSlotUncached[8] = {};
IOMemoryMap *padShownView = nullptr, *padNextView = nullptr;
IOMemoryMap *padShownView1 = nullptr, *padNextView1 = nullptr;
int padShownSlot1 = -1, padPendingSlot1 = -1, padAllocSlot0 = -1;
unsigned padNextStride = 0, padNextStride1 = 0;
unsigned padLastCounter[2]{};
bool padHaveDirectCounter = false;
enum PadMissStage : unsigned { BeforeFenceQuery, WaitingForFence, PreparingSurface, CleaningToProgram, MissingSample };
const OriginalLegacySwapRequest *padMeasuredSwap = nullptr;
PadMissStage padMissStage = MissingSample;
bool padSawReadyFence = false;
uint64_t padRetryAt = 0;
uint32_t *padHalfRow = nullptr;
struct PadSourceView { IOMemoryDescriptor *descriptor; IOMemoryMap *view; uint64_t lastUse; bool preserveCache; };
PadSourceView padSources[8] = {};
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
IOCommandGate *padHzGate = nullptr;
IOTimerEventSource *padAutoHzTimer = nullptr;
IOMemoryMap *padDsiHostMap[2] = {};
volatile uint32_t *padDsiHost[2] = {};
uint32_t padDsiSavedDb[2] = {};
unsigned padActivePanelHz = 120;
uint64_t padAutoLastSwapNs = 0, padAutoWinStartNs = 0;
uint32_t padAutoWinSwaps = 0, padAutoFastStreak = 0;
bool padInFenceAction = false;
uint64_t padLastNotify = 0, padLastHwNotify = 0;
uint64_t padLastLatchAbs = 0, padLastHwVblankAbs = 0;
pad_timed_present::PeriodEstimator padPeriodEst{};
uint32_t padVblankMisses = 0;
struct PadScanGeom {
    uint32_t sx, sy, sw, sh;
    uint32_t dx, dy, dw, dh;
    bool operator==(const PadScanGeom &o) const {
        return sx == o.sx && sy == o.sy && sw == o.sw && sh == o.sh &&
               dx == o.dx && dy == o.dy && dw == o.dw && dh == o.dh;
    }
};
static constexpr PadScanGeom padFullGeom{0, 0, padWidth, padHeight, 0, 0, padWidth, padHeight};
static constexpr unsigned padDmaPipeMask = (1u << 11) | (1u << 12) | (1u << 24) | (1u << 25);
struct PadSwapLayer {
    bool active;
    bool updated;
    bool scaled;
    OSObject *surface;
    PadScanGeom geom;
};
struct PadSwapPlan {
    PadSwapLayer layers[2];
    uint32_t activeMask;
    bool singleFull;
    bool blank;
};
uint32_t padCtlLayerSaved[4] = {};
uint32_t padQseedOpSaved[4] = {};
uint32_t padOpModeSaved[4] = {};
uint32_t padQseedVersion = 0;
uint32_t padVig1OutXy = 0;
bool padDmaInited = false;
bool padDmaWasActive = false;
bool padVigWasOnTop = false;
bool padCustomMode = false;
bool padCurActive[2] = {};
bool padNextActive[2] = {};
PadScanGeom padCurGeom[2] = {padFullGeom, padFullGeom};
PadScanGeom padNextGeom[2] = {padFullGeom, padFullGeom};
unsigned padCurStride[2] = {};
bool padValActive[2] = {};
bool padValScaled[2] = {};
uint32_t padLastFlushMask = padPipeMask;
uint32_t padShadowFlushMask = 0;
static constexpr unsigned kPadValidatedSlots = 32;
PadSwapPlan padValidatedPlans[kPadValidatedSlots];
bool padValidatedPlanValid[kPadValidatedSlots];

static IOSimpleLock *padEnsureValLock() {
    static IOSimpleLock *lockPtr = nullptr;
    IOSimpleLock *l = __atomic_load_n(&lockPtr, __ATOMIC_ACQUIRE);
    if (l) return l;
    IOSimpleLock *fresh = IOSimpleLockAlloc();
    if (!fresh) return nullptr;
    IOSimpleLock *expected = nullptr;
    if (!__atomic_compare_exchange_n(&lockPtr, &expected, fresh, false, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
        IOSimpleLockFree(fresh);
        return expected;
    }
    return fresh;
}
IOInterruptState padValLock() const {
    IOSimpleLock *l = padEnsureValLock();
    return l ? IOSimpleLockLockDisableInterrupt(l) : 0;
}
void padValUnlock(IOInterruptState st) const {
    IOSimpleLock *l = padEnsureValLock();
    if (l) IOSimpleLockUnlockEnableInterrupt(l, st);
}
bool padIsLiveSwap(const OriginalLegacySwapRequest *r) const {
    if (!r) return false;
    return r == padPending || r == padActiveRequest || r == padTimedRequest ||
           r == fenceFor || r == gpuRequest || r == latchRequest ||
           r == pendingSwapRequest() || r == padFamilyCurrent();
}
// Walk IOMobileFramebufferLegacy's live pending tailq (head at +8200, next at +4040).
// Call only while holding the display workloop gate.
bool padIsQueuedSwap(const OriginalLegacySwapRequest *r) const {
    if (!r) return false;
    const OriginalLegacySwapRequest *node = pendingSwapRequest();
    for (unsigned hops = 0; node && hops < 64; ++hops) {
        if (node == r) return true;
        const OriginalLegacySwapRequest *next = nullptr;
        memcpy(&next, reinterpret_cast<const unsigned char *>(node) + 4040, sizeof(next));
        node = next;
    }
    return false;
}
void padStoreValidatedPlan(const OriginalLegacySwapRequest *request, const PadSwapPlan &plan) {
    const IOInterruptState st = padValLock();
    for (unsigned i = 0; i < kPadValidatedSlots; ++i) {
        if (validated[i] == request) {
            padValidatedPlans[i] = plan;
            padValidatedPlanValid[i] = true;
            break;
        }
    }
    padValUnlock(st);
}
bool padCopyValidatedPlan(const OriginalLegacySwapRequest *request, PadSwapPlan *out) const {
    if (!out) return false;
    bool found = false;
    const IOInterruptState st = padValLock();
    for (unsigned i = 0; i < kPadValidatedSlots; ++i) {
        if (validated[i] == request && padValidatedPlanValid[i]) {
            *out = padValidatedPlans[i];
            found = true;
            break;
        }
    }
    padValUnlock(st);
    return found;
}
void padForgetValidatedPlan(const OriginalLegacySwapRequest *request) {
    for (unsigned i = 0; i < kPadValidatedSlots; ++i) {
        if (validated[i] == request) padValidatedPlanValid[i] = false;
    }
}
void padClearValidatedPlans() {
    const IOInterruptState st = padValLock();
    for (unsigned i = 0; i < kPadValidatedSlots; ++i) padValidatedPlanValid[i] = false;
    padValUnlock(st);
}
// Safe workloop-gated cleanup for requests dropped by IOMFB without retiring.
// Never uses FIFO timestamp order because IOMFB inserts priority/cursor swaps at queue head.
void padPruneStaleValidated() {
    const uint64_t now = nowUs();
    const OriginalLegacySwapRequest *toForget[kPadValidatedSlots];
    unsigned forgetCnt = 0;
    const IOInterruptState st = padValLock();
    for (unsigned i = 0; i < kPadValidatedSlots; ++i) {
        const OriginalLegacySwapRequest *r = validated[i];
        if (!r || !validatedAt[i] || now <= validatedAt[i] + 20000ULL) continue;
        if (padIsLiveSwap(r) || padIsQueuedSwap(r)) continue;
        toForget[forgetCnt++] = r;
        padValidatedPlanValid[i] = false;
        validated[i] = nullptr;
        validatedAt[i] = 0;
        traceRequestIds[i] = 0;
    }
    padValUnlock(st);
    for (unsigned i = 0; i < forgetCnt; ++i) padForgetSwapFence(toForget[i]);
}
unsigned padPickValidatedEvictSlotLocked() const {
    unsigned best = 0;
    uint64_t bestAt = UINT64_MAX;
    for (unsigned i = 0; i < kPadValidatedSlots; ++i) {
        if (!validated[i]) return i;
        if (padIsLiveSwap(validated[i])) continue;
        if (validatedAt[i] < bestAt) {
            bestAt = validatedAt[i];
            best = i;
        }
    }
    return best;
}
PadSwapPlan padResolvePlanForKick(const PadSwapPlan &stored) const {
    PadSwapPlan plan = stored;
    for (unsigned l = 0; l < 2; ++l) {
        if (!plan.layers[l].updated) {
            plan.layers[l].active = padCurActive[l];
            plan.layers[l].scaled = padCurActive[l] && padGeomScaled(padCurGeom[l]);
        }
    }
    plan.activeMask = (plan.layers[0].active ? 1u : 0u) | (plan.layers[1].active ? 2u : 0u);
    plan.blank = (plan.activeMask == 0u);
    plan.singleFull = (plan.activeMask == 1u && plan.layers[0].updated && plan.layers[0].geom == padFullGeom);
    return plan;
}

static bool padGeomScaled(const PadScanGeom &g) {
    return g.sw != g.dw || g.sh != g.dh;
}

void padSyncValidatedState() {
    for (unsigned l = 0; l < 2; ++l) {
        padValActive[l] = padCurActive[l];
        padValScaled[l] = padCurActive[l] && padGeomScaled(padCurGeom[l]);
    }
}

static bool padDetachEnabled() {
    unsigned enabled = 1;
    PE_parse_boot_argn("opd2404-dpu-detach", &enabled, sizeof(enabled));
    return enabled != 0;
}

static bool padExtractSwap(const OriginalLegacySwapRequest *request, uint32_t dispW, uint32_t dispH,
                           const bool prevActive[2], const bool prevScaled[2],
                           PadSwapPlan *outPlan, unsigned *outReason) {
    PadSwapPlan plan{};
    auto bytes = reinterpret_cast<const unsigned char *>(request);
    auto word = [&](unsigned offset) { uint32_t v = 0; memcpy(&v, bytes + offset, 4); return v; };
    OSObject *surfaces[4] = {};
    memcpy(surfaces, bytes + kRequestSurfaces, sizeof(surfaces));
    const uint32_t updated = word(kRequestMasks);
    // Note: kRequestMasks+4 is IOMFB's layers_completed/ready mask (set immediately for
    // disabled/null layers and ORed with (1<<l) by swap_submit_gated/swap_signal when each
    // surface's GPU render completes). Always use surfaces[l] == nullptr to detect a disabled layer.
    const uint32_t completed = word(kRequestMasks + 4);
    const uint32_t background = word(kRequestMasks + 8);
    const uint32_t known = 0x8000000fU;
    if (((updated | completed) & ~known) || (completed & ~updated)) {
        if (outReason) *outReason = 2;
        return false;
    }
    if (surfaces[2] || surfaces[3]) {
        if (outReason) *outReason = 2;
        return false;
    }
    if (background != 0 && background != 0xff000000U) {
        if (outReason) *outReason = 2;
        return false;
    }
    bool optionsOk = true;
    for (unsigned offset = kRequestOptions; offset <= kRequestOptions + 8; offset += 4)
        optionsOk = optionsOk && word(offset) == 0;
    if (!dispW || !dispH || !optionsOk || word(kRequestDims) != dispW || word(kRequestDims + 4) != dispH) {
        if (outReason) *outReason = 3;
        return false;
    }
    const bool detach = padDetachEnabled();
    for (unsigned l = 0; l < 2; ++l) {
        const bool upd = ((updated >> l) & 1U) != 0;
        if (!upd) {
            plan.layers[l].active = prevActive[l];
            plan.layers[l].updated = false;
            plan.layers[l].scaled = prevActive[l] && prevScaled[l];
            continue;
        }
        plan.layers[l].updated = true;
        OSObject *surf = surfaces[l];
        if (!surf) {
            plan.layers[l].active = false;
            plan.layers[l].scaled = false;
            continue;
        }
        if (!surf->metaCast("IOSurface")) {
            if (outReason) *outReason = 2;
            return false;
        }
        if (l == 1 && !detach) {
            if (outReason) *outReason = 2;
            return false;
        }
        const uint32_t layerFlags = word(0x268u + l * 4u);
        if (layerFlags & 7U) {
            if (outReason) *outReason = 3;
            return false;
        }
        uint32_t srect[4] = {}, drect[4] = {};
        memcpy(srect, bytes + kRequestRect0 + l * 16u, sizeof(srect));
        memcpy(drect, bytes + kRequestRect1 + l * 16u, sizeof(drect));
        const PadScanGeom g{srect[0], srect[1], srect[2], srect[3], drect[0], drect[1], drect[2], drect[3]};
        const bool isFull = (g.sx == 0 && g.sy == 0 && g.sw == dispW && g.sh == dispH &&
                             g.dx == 0 && g.dy == 0 && g.dw == dispW && g.dh == dispH);
        if (!isFull) {
            if (!detach || !g.sw || !g.sh || !g.dw || !g.dh) {
                if (outReason) *outReason = 3;
                return false;
            }
            if (g.dx > dispW || g.dw > dispW - g.dx || g.dy > dispH || g.dh > dispH - g.dy) {
                if (outReason) *outReason = 3;
                return false;
            }
            if (g.dw > g.sw * 4u || g.sw > g.dw * 4u || g.dh > g.sh * 4u || g.sh > g.dh * 4u) {
                if (outReason) *outReason = 3;
                return false;
            }
        }
        plan.layers[l].active = true;
        plan.layers[l].surface = surf;
        plan.layers[l].geom = g;
        plan.layers[l].scaled = padGeomScaled(g);
    }
    plan.activeMask = (plan.layers[0].active ? 1u : 0u) | (plan.layers[1].active ? 2u : 0u);
    if (plan.activeMask == 0) {
        if ((updated & 3U) == 0 && !(updated & 0x80000000U)) {
            if (outReason) *outReason = 2;
            return false;
        }
        plan.blank = true;
    } else if (plan.activeMask == 3u) {
        if (!detach) {
            if (outReason) *outReason = 2;
            return false;
        }
        // Only VIG0..3 carry QSEED4 scalers; DMA0..3 are unscaled. Reject if both active layers scale.
        if (plan.layers[0].scaled && plan.layers[1].scaled) {
            if (outReason) *outReason = 3;
            return false;
        }
    }
    plan.singleFull = (plan.activeMask == 1u && plan.layers[0].updated &&
                       plan.layers[0].geom.sx == 0 && plan.layers[0].geom.sy == 0 &&
                       plan.layers[0].geom.sw == dispW && plan.layers[0].geom.sh == dispH &&
                       plan.layers[0].geom.dx == 0 && plan.layers[0].geom.dy == 0 &&
                       plan.layers[0].geom.dw == dispW && plan.layers[0].geom.dh == dispH);
    if (outPlan) *outPlan = plan;
    if (outReason) *outReason = 0;
    return true;
}

static void padRecordRejectedSwap(const OriginalLegacySwapRequest *request, unsigned reason) {
    __atomic_fetch_add(&opd2404_dpu_detach_stats[3], 1u, __ATOMIC_RELAXED);
    if (!request) return;
    auto bytes = reinterpret_cast<const unsigned char *>(request);
    auto word = [&](unsigned offset) { uint32_t v = 0; memcpy(&v, bytes + offset, 4); return v; };
    OSObject *surfaces[4] = {};
    memcpy(surfaces, bytes + kRequestSurfaces, sizeof(surfaces));
    uint32_t lmask = 0;
    for (unsigned i = 0; i < 4; ++i) if (surfaces[i]) lmask |= (1u << i);
    opd2404_dpu_detach_stats[4] = reason;
    opd2404_dpu_detach_stats[5] = word(kRequestMasks);
    opd2404_dpu_detach_stats[6] = word(kRequestMasks + 4);
    opd2404_dpu_detach_stats[7] = word(kRequestMasks + 8);
    opd2404_dpu_detach_stats[8] = word(kRequestOptions);
    opd2404_dpu_detach_stats[9] = word(kRequestOptions + 4);
    opd2404_dpu_detach_stats[10] = word(kRequestOptions + 8);
    opd2404_dpu_detach_stats[11] = lmask | ((word(0x268) & 0xfu) << 8) | ((word(0x26c) & 0xfu) << 12);
}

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

uint64_t padEffectivePeriod() const {
    return (padActivePanelHz == 60u && vsyncHz == 120u) ? (vsyncInterval * 2u) : vsyncInterval;
}

void padObserveVblankPeriod(uint64_t edge) {
    const uint64_t nom = padEffectivePeriod();
    if (nom) {
        __atomic_store_n(&opd2404_display_pacing[9], nom, __ATOMIC_RELAXED);
        if (padPeriodEst.observe(edge, padLastHwVblankAbs, nom)) {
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
    const uint64_t period = padPeriodEst.measured ? padPeriodEst.measured : padEffectivePeriod();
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

void padNoteSwapInfoTime(uint64_t ts) {
    if (!ts) ts = mach_absolute_time();
    auto *self = reinterpret_cast<unsigned char *>(this);
    uint64_t prev = 0;
    memcpy(&prev, self + kLegacySwapInfoTime, sizeof(prev));
    if (ts <= prev) ts = prev + 1;
    const uint64_t delta = prev ? (ts - prev) : padEffectivePeriod();
    memcpy(self + kLegacySwapInfoTime, &ts, sizeof(ts));
    memcpy(self + kLegacySwapInfoTime + 8, &delta, sizeof(delta));
}

uint64_t padSwapCompletionTime() {
    const uint64_t now = mach_absolute_time();
    uint64_t ts = padLastLatchAbs;
    const uint64_t maxAge = padEffectivePeriod() * 2ULL;
    if (!ts || ts > now || (maxAge && now - ts > maxAge)) ts = now;
    padNoteSwapInfoTime(ts);
    return ts;
}

void padNotifyRelbuf(uint32_t swapID, uint64_t shownAt = 0) {
    if (!swapID || __atomic_load_n(&opd2404_relbuf_notify_mode, __ATOMIC_RELAXED) == 0) return;
    void *relbufHead = nullptr;
    memcpy(&relbufHead, reinterpret_cast<const unsigned char *>(this) + 0x2098, sizeof(relbufHead));
    if (!relbufHead) {
        __atomic_fetch_add(&opd2404_display_pacing[1], 1ULL, __ATOMIC_RELAXED);
        return;
    }
    if (!shownAt) shownAt = padLastLatchAbs ? padLastLatchAbs : mach_absolute_time();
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
    self->padNoteSwapInfoTime(edge);
    self->padLatch();
    if (self->padTimedRequest) {
        self->padTimedRequest = nullptr;
        if (self->padTimedTimer) self->padTimedTimer->cancelTimeout();
        self->kickSwapQueue();
    }
    const uint64_t period = self->padEffectivePeriod();
    if (self->vsyncTimer && !self->padBlanked && self->vsyncWanted() &&
        mach_absolute_time() - edge < period) self->padLastHwNotify = edge;
    if (edge == self->padLastHwNotify &&
        edge > self->padLastNotify && edge - self->padLastNotify >= period * 3 / 4) {
        self->padLastNotify = edge;
        native_legacy_vsync_notify(self, edge, continuous, period);
        native_legacy_vsync_observed(1, self->padActivePanelHz ? self->padActivePanelHz : self->vsyncHz);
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
    if (auto *hzGate = IOCommandGate::commandGate(this, &NativeLegacyDisplay::padHzAction)) {
        if (loop->addEventSource(hzGate) == kIOReturnSuccess) {
            retain();
            state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
            padVblank.hzDisplay = this;
            padVblank.hzGate = padHzGate = hzGate;
            IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
        } else OSSafeReleaseNULL(hzGate);
    }
    if (!padAutoHzTimer) {
        if (auto *t = IOTimerEventSource::timerEventSource(this, &NativeLegacyDisplay::padAutoHzIdleFired)) {
            if (loop->addEventSource(t) == kIOReturnSuccess) {
                padAutoHzTimer = t;
                unsigned autoEn = 0;
                PE_parse_boot_argn("opd2404-panel-auto-hz", &autoEn, sizeof(autoEn));
                __atomic_store_n(&opd2404_panel_auto_hz, autoEn ? 1 : 0, __ATOMIC_RELEASE);
                if (autoEn) padAutoHzTimer->setTimeoutMS(1000);
            } else {
                t->release();
            }
        }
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
    padVblank.hzGate = nullptr;
    padVblank.hzDisplay = nullptr;
    padVblank.source = nullptr;
    padVblank.regs = nullptr;
    padVblank.absolute = padVblank.continuous = 0;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    if (padFenceGate) {
        getWorkLoop()->removeEventSource(padFenceGate);
        OSSafeReleaseNULL(padFenceGate);
        release();
    }
    if (padHzGate) {
        getWorkLoop()->removeEventSource(padHzGate);
        OSSafeReleaseNULL(padHzGate);
        release();
    }
    if (padAutoHzTimer) {
        padAutoHzTimer->cancelTimeout();
        getWorkLoop()->removeEventSource(padAutoHzTimer);
        OSSafeReleaseNULL(padAutoHzTimer);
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
static unsigned padDma(unsigned i) { return 0x25000 + 0x2000 * i; }
static unsigned padLm(unsigned i) { return 0x45000 + 0x1000 * i; }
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
    padDpuMap = padMapWindow(0x0ae00000, 0x50000, kIOMapInhibitCache);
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
        padCtlLayerSaved[i] = padRead(0x16000 + i * 4);
        padQseedOpSaved[i] = padRead(p + 0xa04);
        padOpModeSaved[i] = padRead(p + 0x38);
    }
    padQseedVersion = padRead(padPipe(0) + 0xa00);
    padVig1OutXy = padRead(padPipe(1) + 0x10);
    opd2404_dpu_detach_stats[24] = padCtlLayerSaved[0];
    opd2404_dpu_detach_stats[25] = padCtlLayerSaved[1];
    opd2404_dpu_detach_stats[26] = padCtlLayerSaved[2];
    opd2404_dpu_detach_stats[27] = padCtlLayerSaved[3];
    opd2404_dpu_detach_stats[28] = padQseedVersion;
    opd2404_dpu_detach_stats[29] = padQseedOpSaved[0];
    opd2404_dpu_detach_stats[30] = padVig1OutXy;
    opd2404_dpu_detach_stats[31] = padRead(0x45068);
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned p = padPipe(i);
        padDpuDiag.vig[i][0] = padRead(p + 0x00);
        padDpuDiag.vig[i][1] = padRead(p + 0x08);
        padDpuDiag.vig[i][2] = padRead(p + 0x0c);
        padDpuDiag.vig[i][3] = padRead(p + 0x10);
        padDpuDiag.vig[i][4] = padRead(p + 0x14);
        padDpuDiag.vig[i][5] = padRead(p + 0x24);
        padDpuDiag.vig[i][6] = padRead(p + 0x30);
        padDpuDiag.vig[i][7] = padRead(p + 0x34);
        padDpuDiag.vig[i][8] = padRead(p + 0x38);
        padDpuDiag.vig[i][9] = padRead(p + 0x100);
        padDpuDiag.vig[i][10] = padRead(p + 0x104);
        padDpuDiag.vig[i][11] = padRead(p + 0x108);
        const unsigned m = padLm(i);
        padDpuDiag.lm[i][0] = padRead(m + 0x00);
        padDpuDiag.lm[i][1] = padRead(m + 0x04);
        padDpuDiag.lm[i][2] = padRead(m + 0x08);
        padDpuDiag.lm[i][3] = padRead(m + 0x10);
        padDpuDiag.lm[i][4] = padRead(m + 0x68);
        padDpuDiag.lm[i][5] = padRead(m + 0x6c);
        padDpuDiag.lm[i][6] = padRead(m + 0x80);
        padDpuDiag.lm[i][7] = padRead(m + 0x84);
        padDpuDiag.ctl[0 + i] = padRead(0x16000 + i * 4);
        padDpuDiag.ctl[6 + i] = padRead(0x16040 + i * 4);
        padDpuDiag.ctl[10 + i] = padRead(0x16070 + i * 4);
        padDpuDiag.ctl[14 + i] = padRead(0x160a0 + i * 4);
    }
    padDpuDiag.ctl[4] = padRead(0x16014);
    padDpuDiag.ctl[5] = padRead(0x16018);
    padDpuDiag.ctl[20] = padRead(0x160e4);
    padDpuDiag.ctl[21] = padRead(0x160e8);
    padDpuDiag.ctl[22] = padRead(0x160f4);
    padDpuDiag.ctl[23] = padRead(0x160fc);
    padDpuDiag.bootUnderrun[0] = padRead(0x36268);
    padDpuDiag.bootUnderrun[1] = padRead(0x37268);
    padDpuDiag.valid = true;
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
            __atomic_store_n(&opd2404_panel_active_hz, 120, __ATOMIC_RELEASE);
            padActivePanelHz = 120u;
            opd2404_panel_mode[0] = 4;
            for (unsigned i = 0; i < 2; ++i) {
                host[i][0x1e8 / 4] = savedDb[i];
                padDsiHostMap[i] = maps[i];
                padDsiHost[i] = host[i];
                padDsiSavedDb[i] = savedDb[i];
                maps[i] = nullptr;
            }
            __asm__ volatile("dsb sy" ::: "memory");
        } else {
            padSetPeriods(host, padSlowLines);
            IOSleep(40);
            opd2404_panel_mode[0] = 5;
            for (unsigned i = 0; i < 2; ++i) host[i][0x1e8 / 4] = savedDb[i];
            __asm__ volatile("dsb sy" ::: "memory");
        }
    }
    for (auto &map : maps) OSSafeReleaseNULL(map);
}
IOReturn padSwitchPanelHz(unsigned targetHz) {
    if (targetHz != 60u && targetHz != 120u) return kIOReturnBadArgument;
    if (!padDsiHost[0] || !padDsiHost[1] || !padDpu || padBlanked || opd2404_panel_mode[1] != 120u)
        return kIOReturnNotReady;
    if (targetHz == padActivePanelHz) return kIOReturnSuccess;
    if (padRead(0x16018) & (1u << 31)) return kIOReturnBusy;
    const unsigned lines = (targetHz == 60u) ? padSlowLines : padFastLines;
    padSetPeriods(padDsiHost, lines);
    padActivePanelHz = targetHz;
    padPeriodEst = {};
    padLastHwVblankAbs = 0;
    __atomic_store_n(&opd2404_panel_active_hz, int(targetHz), __ATOMIC_RELEASE);
    __atomic_fetch_add(&opd2404_panel_hz_switches, 1u, __ATOMIC_RELAXED);
    return kIOReturnSuccess;
}
void padAutoHzObserveSwap(uint64_t nowAbs) {
    if (!__atomic_load_n(&opd2404_panel_auto_hz, __ATOMIC_ACQUIRE) || padBlanked) return;
    uint64_t nowNs = 0;
    absolutetime_to_nanoseconds(nowAbs, &nowNs);
    if (padActivePanelHz == 60u) {
        // At 60 Hz panel latches are physically 16.67 ms apart, so detect >60 Hz demand
        // via a queued backlog at latch time rather than impossible <12.5 ms latch spacing.
        if (pendingSwapRequest() != nullptr) {
            if (++padAutoFastStreak >= 2u) {
                (void)padSwitchPanelHz(120u);
                padAutoWinStartNs = nowNs;
                padAutoWinSwaps = 0u;
                padAutoFastStreak = 0u;
            }
        } else {
            padAutoFastStreak = 0u;
        }
    } else if (padAutoLastSwapNs && nowNs > padAutoLastSwapNs) {
        const uint64_t dtNs = nowNs - padAutoLastSwapNs;
        if (dtNs < 12500000ULL) ++padAutoFastStreak;
        else if (dtNs >= 13500000ULL) padAutoFastStreak = 0u;
    }
    padAutoLastSwapNs = nowNs;
    if (!padAutoWinStartNs) padAutoWinStartNs = nowNs;
    ++padAutoWinSwaps;
    if (nowNs >= padAutoWinStartNs + 1000000000ULL) {
        if (padActivePanelHz == 120u && padAutoWinSwaps <= 64u && padAutoFastStreak == 0u) {
            (void)padSwitchPanelHz(60u);
        }
        padAutoWinStartNs = nowNs;
        padAutoWinSwaps = 0u;
    }
    if (padAutoHzTimer && padActivePanelHz == 120u) {
        padAutoHzTimer->setTimeoutMS(500);
    }
}
static void padAutoHzIdleFired(OSObject *owner, IOTimerEventSource *) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    if (!__atomic_load_n(&opd2404_panel_auto_hz, __ATOMIC_ACQUIRE) || self->padBlanked || self->padPending) return;
    if (self->padActivePanelHz == 120u) {
        uint64_t nowNs = 0;
        absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
        if (!self->padAutoLastSwapNs || nowNs >= self->padAutoLastSwapNs + 400000000ULL) {
            if (self->padSwitchPanelHz(60u) == kIOReturnBusy && self->padAutoHzTimer)
                self->padAutoHzTimer->setTimeoutMS(50);
        }
    }
}
static IOReturn padHzAction(OSObject *owner, void *arg0, void *, void *, void *) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    const unsigned reqHz = static_cast<unsigned>(uintptr_t(arg0));
    if (reqHz == 0u) {
        __atomic_store_n(&opd2404_panel_auto_hz, 1, __ATOMIC_RELEASE);
        if (self->padAutoHzTimer && self->padActivePanelHz == 120u)
            self->padAutoHzTimer->setTimeoutMS(500);
        return kIOReturnSuccess;
    }
    __atomic_store_n(&opd2404_panel_auto_hz, 0, __ATOMIC_RELEASE);
    return self->padSwitchPanelHz(reqHz);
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
    if (shownSlot >= 0 || pendingSlot >= 0 || padShownSlot1 >= 0 || padPendingSlot1 >= 0 || padCustomMode) {
        // A power request can arrive between a direct submit and its latch.
        // The replacement is the cleared firmware frame. Keep all surface
        // references until the pipes have latched the replacement.
        padProgram(false);
        if (!padWaitBootLatch()) return false;
        pendingSlot = shownSlot = -1;
        padPendingSlot1 = padShownSlot1 = padAllocSlot0 = -1;
        padNextTail = padTailShown = false;
        padCurActive[0] = padCurActive[1] = false;
        padNextActive[0] = padNextActive[1] = false;
        padSyncValidatedState();
        OSSafeReleaseNULL(padShownView);
        OSSafeReleaseNULL(padNextView);
        OSSafeReleaseNULL(padShownView1);
        OSSafeReleaseNULL(padNextView1);
        opd2404_scanout_latched(nullptr, 0, 0);
    }
    padBlanked = true;
    padArmVblank();
    return true;
}
void padInitDmaPipes() {
    if (padDmaInited) return;
    const unsigned vig0 = padPipe(0);
    const uint32_t fetchCfg = padRead(vig0 + 0x48);
    const uint32_t dangerLut = padRead(vig0 + 0x60);
    const uint32_t safeLut = padRead(vig0 + 0x64);
    const uint32_t qosCtrl = padRead(vig0 + 0x6c);
    const uint32_t creq0 = padRead(vig0 + 0x74);
    const uint32_t creq1 = padRead(vig0 + 0x78);
    const uint32_t cdpCntl = padRead(vig0 + 0x134);
    const uint32_t clkCtrl = padRead(vig0 + 0x330);
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned d = padDma(i);
        padWrite(d + 0x28, 0u);
        padWrite(d + 0x3c, 0u);
        padWrite(d + 0x40, 0u);
        padWrite(d + 0x44, 0u);
        padWrite(d + 0x48, fetchCfg);
        padWrite(d + 0x60, dangerLut);
        padWrite(d + 0x64, safeLut);
        padWrite(d + 0x6c, qosCtrl);
        padWrite(d + 0x74, creq0);
        padWrite(d + 0x78, creq1);
        padWrite(d + 0xb4, 0u);
        padWrite(d + 0x134, cdpCntl);
        padWrite(d + 0x170, 0u);
        padWrite(d + 0x330, clkCtrl);
        const unsigned lm = padLm(i);
        padWrite(lm + 0x08, 0u);
        padWrite(lm + 0x10, 0u);
        // LM Stage 6 (DPU_STAGE_4, LM_BLEND4 @ +0x80): premultiplied BGRA alpha-over.
        // const_alpha: fg=0xff (bits 23:16), bg=0x00 (bits 7:0).
        // blend_op: FG_ALPHA_FG_CONST(0<<0) | BG_ALPHA_FG_PIXEL(2<<8) | BG_INV_ALPHA(1<<10) = 0x600.
        padWrite(lm + 0x84, 0x00ff0000u);
        padWrite(lm + 0x80, 0x00000600u);
    }
    padDmaInited = true;
}
uint32_t padPairX0(unsigned i) const {
    return (padVig1OutXy == 750u) ? ((i < 2u) ? 0u : 1500u) : (i * 750u);
}
void padProgramLayers(const bool active[2], const uint32_t addr[2], const unsigned stride[2], const PadScanGeom geom[2]) {
    const uint32_t bgraPat = (3u << 24) | (padPattern & 0xffffffu);
    const bool two = active[0] && active[1];
    int vigLayer = -1, dmaLayer = -1;
    uint32_t vigStage = 5u, dmaStage = 6u;
    if (!two) {
        vigLayer = active[0] ? 0 : (active[1] ? 1 : -1);
        vigStage = 5u;
    } else {
        const bool vigOnTop = !padGeomScaled(geom[0]) && padGeomScaled(geom[1]);
        if (vigOnTop) {
            dmaLayer = 0; dmaStage = 5u;
            vigLayer = 1; vigStage = 6u;
        } else {
            vigLayer = 0; vigStage = 5u;
            dmaLayer = 1; dmaStage = 6u;
        }
    }
    const bool simpleFull = (!two && vigLayer >= 0 && geom[vigLayer] == padFullGeom);
    if (simpleFull && !padCustomMode) {
        for (unsigned i = 0; i < 4; ++i) {
            const unsigned p = padPipe(i);
            padWrite(p + 0x14, addr[vigLayer]);
            padWrite(p + 0x24, stride[vigLayer]);
            padWrite(p + 0x30, padFormat);
            padWrite(p + 0x34, bgraPat);
        }
        padLastFlushMask = padPipeMask | padShadowFlushMask;
        __asm__ volatile("dsb sy" ::: "memory");
        padWrite(0x16018, padPipeMask);
        __asm__ volatile("dsb sy" ::: "memory");
        return;
    }
    if (!padDmaInited) padInitDmaPipes();
    static constexpr uint32_t kVigFlush[4] = {1u << 0, 1u << 1, 1u << 2, 1u << 18};
    static constexpr uint32_t kDmaFlush[4] = {1u << 11, 1u << 12, 1u << 24, 1u << 25};
    uint32_t fetchActive = 0u;
    uint32_t flushMask = (1u << 17) | 0x3c0u;
    bool vigOn[4] = {}, dmaOn[4] = {};
    if (vigLayer >= 0) {
        const PadScanGeom &g = geom[vigLayer];
        const bool scaled = padGeomScaled(g);
        const uint32_t stepX = scaled ? static_cast<uint32_t>((uint64_t(g.sw) << 21) / g.dw) : (1u << 21);
        const uint32_t stepY = scaled ? static_cast<uint32_t>((uint64_t(g.sh) << 21) / g.dh) : (1u << 21);
        for (unsigned i = 0; i < 4; ++i) {
            const unsigned p = padPipe(i);
            const unsigned q = p + 0xa00;
            const uint32_t lmX0 = i * 750u, lmX1 = lmX0 + 750u;
            const uint32_t ox0 = g.dx > lmX0 ? g.dx : lmX0;
            const uint32_t ox1 = (g.dx + g.dw) < lmX1 ? (g.dx + g.dw) : lmX1;
            flushMask |= kVigFlush[i];
            if (ox0 >= ox1) {
                padWrite(q + 0x04, padQseedOpSaved[i]);
                continue;
            }
            vigOn[i] = true;
            fetchActive |= (1u << (16u + i));
            const uint32_t outX = ox0 - padPairX0(i), outY = g.dy, outW = ox1 - ox0, outH = g.dh;
            uint32_t srcX = 0, srcY = g.sy, srcW = 0, srcH = g.sh, initX = 0;
            if (!scaled) {
                srcX = g.sx + (ox0 - g.dx);
                srcW = outW;
            } else {
                const uint64_t p0 = uint64_t(ox0 - g.dx) * uint64_t(stepX);
                const uint32_t relX0 = static_cast<uint32_t>(p0 >> 21);
                // SM8650 QSEED4 (ver 0x3003) QSEED3_PHASE_INIT_Y_H (q + 0x90) is 21-bit U0.21
                // in [0, 1 << 21), matching QSEED3_PHASE_STEP_Y_H (U3.21) directly — proven from
                // stock SM8650 libqseed3.so (QSEED3_V1_7/9_LITE::set_params_qseed3 + PipeCalcV2).
                initX = static_cast<uint32_t>(p0 & ((1u << 21) - 1u));
                const uint64_t pEnd = uint64_t(ox1 - 1u - g.dx) * uint64_t(stepX);
                uint32_t relX1 = static_cast<uint32_t>(pEnd >> 21) + 3u;
                if (relX1 > g.sw) relX1 = g.sw;
                if (relX1 <= relX0) relX1 = relX0 + 1u;
                srcX = g.sx + relX0;
                srcW = relX1 - relX0;
            }
            const uint32_t srcSize = (srcH << 16) | srcW;
            padWrite(p + 0x00, srcSize);
            padWrite(p + 0x08, (srcY << 16) | srcX);
            padWrite(p + 0x0c, (outH << 16) | outW);
            padWrite(p + 0x10, (outY << 16) | outX);
            padWrite(p + 0x14, addr[vigLayer]);
            padWrite(p + 0x24, stride[vigLayer]);
            padWrite(p + 0x30, padFormat);
            padWrite(p + 0x34, bgraPat);
            // SM8650 (DPU 10.0) requires MDSS_MDP_OP_PE_OVERRIDE (BIT 31) and explicit
            // SW_PIX_EXT programming on every active pipe (both unscaled and scaled).
            padWrite(p + 0x38, padOpModeSaved[i] | (1u << 31));
            padWrite(p + 0x100, 0u);
            padWrite(p + 0x104, 0u);
            padWrite(p + 0x108, srcSize);
            padWrite(p + 0x110, 0u);
            padWrite(p + 0x114, 0u);
            padWrite(p + 0x118, srcSize);
            padWrite(p + 0x120, 0u);
            padWrite(p + 0x124, 0u);
            padWrite(p + 0x128, srcSize);
            if (scaled) {
                padWrite(q + 0x90, initX & 0x1fffffu);
                padWrite(q + 0x94, 0u);
                padWrite(q + 0x98, initX & 0x1fffffu);
                padWrite(q + 0x9c, 0u);
                padWrite(q + 0x10, stepX & 0xffffffu);
                padWrite(q + 0x14, stepY & 0xffffffu);
                padWrite(q + 0x18, stepX & 0xffffffu);
                padWrite(q + 0x1c, stepY & 0xffffffu);
                padWrite(q + 0x20, 0x02040204u); // QSEED4 preload H=4, V=2
                padWrite(q + 0x40, srcSize);
                padWrite(q + 0x44, srcSize);
                padWrite(q + 0x48, (outH << 16) | outW);
                // EN | BIL(3)<<16 | NON_DX(BIT14) | ALPHA_EN(BIT10) | ALPHA_BIL(1)<<29 | BLEND_CFG(BIT31)
                padWrite(q + 0x04, (1u << 0) | (3u << 16) | (1u << 14) | (1u << 10) | (1u << 29) | (1u << 31));
            } else {
                padWrite(q + 0x04, padQseedOpSaved[i]);
            }
        }
    }
    if (dmaLayer >= 0) {
        const PadScanGeom &g = geom[dmaLayer];
        for (unsigned i = 0; i < 4; ++i) {
            const uint32_t lmX0 = i * 750u, lmX1 = lmX0 + 750u;
            const uint32_t ox0 = g.dx > lmX0 ? g.dx : lmX0;
            const uint32_t ox1 = (g.dx + g.dw) < lmX1 ? (g.dx + g.dw) : lmX1;
            if (ox0 >= ox1) continue;
            dmaOn[i] = true;
            fetchActive |= (1u << i);
            flushMask |= kDmaFlush[i];
            const unsigned d = padDma(i);
            const uint32_t outX = ox0 - padPairX0(i), outY = g.dy, outW = ox1 - ox0, outH = g.dh;
            const uint32_t srcX = g.sx + (ox0 - g.dx), srcY = g.sy;
            const uint32_t srcSize = (outH << 16) | outW;
            padWrite(d + 0x00, srcSize);
            padWrite(d + 0x08, (srcY << 16) | srcX);
            padWrite(d + 0x0c, srcSize);
            padWrite(d + 0x10, (outY << 16) | outX);
            padWrite(d + 0x14, addr[dmaLayer]);
            padWrite(d + 0x24, stride[dmaLayer]);
            padWrite(d + 0x30, padFormat);
            padWrite(d + 0x34, bgraPat);
            padWrite(d + 0x38, 1u << 31);
            padWrite(d + 0x100, 0u);
            padWrite(d + 0x104, 0u);
            padWrite(d + 0x108, srcSize);
            padWrite(d + 0x110, 0u);
            padWrite(d + 0x114, 0u);
            padWrite(d + 0x118, srcSize);
            padWrite(d + 0x120, 0u);
            padWrite(d + 0x124, 0u);
            padWrite(d + 0x128, srcSize);
        }
    }
    if (padDmaWasActive) flushMask |= padDmaPipeMask;
    if (padVig1OutXy == 750u) {
        uint32_t l01 = (1u << 24);
        if (vigOn[0]) l01 |= (vigStage << 0);
        if (vigOn[1]) l01 |= (vigStage << 3);
        if (dmaOn[0]) l01 |= (dmaStage << 18);
        if (dmaOn[1]) l01 |= (dmaStage << 21);
        padWrite(0x16000, l01);
        padWrite(0x16004, l01);
        padWrite(0x16040, 0u);
        padWrite(0x16044, 0u);
        padWrite(0x16070, 0u);
        padWrite(0x16074, 0u);
        uint32_t l23 = (1u << 24);
        if (vigOn[2]) l23 |= (vigStage << 6);
        if (vigOn[3]) l23 |= (vigStage << 26);
        uint32_t e23 = 0u;
        if (dmaOn[2]) e23 |= (dmaStage << 0);
        if (dmaOn[3]) e23 |= (dmaStage << 4);
        padWrite(0x16008, l23);
        padWrite(0x1600c, l23);
        padWrite(0x16048, 0u);
        padWrite(0x1604c, 0u);
        padWrite(0x16078, e23);
        padWrite(0x1607c, e23);
    } else {
        static constexpr uint32_t kVigShift[4] = {0, 3, 6, 26};
        for (unsigned i = 0; i < 4; ++i) {
            uint32_t l = (1u << 24);
            uint32_t e2 = 0u;
            if (vigOn[i]) l |= (vigStage << kVigShift[i]);
            if (dmaOn[i]) {
                if (i == 0) l |= (dmaStage << 18);
                else if (i == 1) l |= (dmaStage << 21);
                else if (i == 2) e2 |= (dmaStage << 0);
                else e2 |= (dmaStage << 4);
            }
            padWrite(0x16000 + i * 4, l);
            padWrite(0x16040 + i * 4, 0u);
            padWrite(0x16070 + i * 4, e2);
        }
    }
    padWrite(0x160fc, fetchActive);
    padCustomMode = !simpleFull;
    padDmaWasActive = (dmaLayer >= 0);
    padVigWasOnTop = (two && vigLayer == 1);
    if (two) __atomic_fetch_add(&opd2404_dpu_detach_stats[33], 1u, __ATOMIC_RELAXED);
    else if (!simpleFull) __atomic_fetch_add(&opd2404_dpu_detach_stats[2], 1u, __ATOMIC_RELAXED);
    padLastFlushMask = flushMask | padShadowFlushMask;
    __asm__ volatile("dsb sy" ::: "memory");
    padWrite(0x16018, flushMask);
    __asm__ volatile("dsb sy" ::: "memory");
}
void padProgram(bool tail, uint32_t directAddress = 0, unsigned directStride = 0) {
    if (directAddress) {
        const bool active[2] = {true, false};
        const uint32_t addr[2] = {directAddress, 0u};
        const unsigned stride[2] = {directStride, 0u};
        const PadScanGeom geom[2] = {padFullGeom, padFullGeom};
        padProgramLayers(active, addr, stride, geom);
        return;
    }
    const unsigned address = tail ? padTail : padBase;
    const unsigned stride = tail ? padPitch : 12000;
    const uint32_t fmt = tail ? 0x2243f : padFormat;
    const uint32_t pat = tail ? (padPattern & 0xffffff) : padPattern;
    uint32_t flushMask = padPipeMask;
    if (padCustomMode) {
        for (unsigned i = 0; i < 4; ++i) {
            const unsigned p = padPipe(i);
            const unsigned q = p + 0xa00;
            const uint32_t outX = i * 750u - padPairX0(i);
            const uint32_t bootSz = (padHeight << 16) | 750u;
            padWrite(p + 0x00, bootSz);
            padWrite(p + 0x08, i * 750u);
            padWrite(p + 0x0c, bootSz);
            padWrite(p + 0x10, outX);
            padWrite(p + 0x38, padOpModeSaved[i] | (1u << 31));
            padWrite(p + 0x100, 0u);
            padWrite(p + 0x104, 0u);
            padWrite(p + 0x108, bootSz);
            padWrite(p + 0x110, 0u);
            padWrite(p + 0x114, 0u);
            padWrite(p + 0x118, bootSz);
            padWrite(p + 0x120, 0u);
            padWrite(p + 0x124, 0u);
            padWrite(p + 0x128, bootSz);
            padWrite(q + 0x04, padQseedOpSaved[i]);
            padWrite(0x16000 + i * 4, padCtlLayerSaved[i]);
            padWrite(0x16040 + i * 4, 0u);
            padWrite(0x16070 + i * 4, 0u);
        }
        padWrite(0x160fc, 0xf0000u);
        flushMask |= (padDmaWasActive ? padDmaPipeMask : 0u) | (1u << 17) | 0x3c0u;
        padCustomMode = false;
        padDmaWasActive = false;
        padVigWasOnTop = false;
    }
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned p = padPipe(i);
        padWrite(p + 0x14, address);
        padWrite(p + 0x24, stride);
        // sde_hw_sspp_setup_format, interleaved RGB888: tight, three 8-bit components.
        padWrite(p + 0x30, fmt);
        padWrite(p + 0x34, pat);
    }
    padLastFlushMask = flushMask | padShadowFlushMask;
    __asm__ volatile("dsb sy" ::: "memory");
    padWrite(0x16018, flushMask);
    __asm__ volatile("dsb sy" ::: "memory");
}
bool padWaitBootLatch() {
    uint32_t frame[2] = {padRead(0x360ac), padRead(0x370ac)};
    for (unsigned i = 0; i < 60; ++i) {
        if (!(padRead(0x16018) & padLastFlushMask) && padRead(0x360ac) != frame[0] &&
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
void padRecordQueueStats(const OriginalLegacySwapRequest *request) {
    if (!padLastLatchUs) return;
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
void padFinishSubmitCommon(const OriginalLegacySwapRequest *request, bool isDirect) {
    if (isDirect && padCommitDirect && padOverlapEnabled() && activateOnlyPendingSwap(request)) {
        padActiveRequest = request;
        __atomic_fetch_add(&opd2404_committed_swaps[0], 1, __ATOMIC_RELAXED);
    }
    padArmVblank();
    ++opd2404_flip_stats[1];
    const bool irqTiming = padVblankSource && padVblankMisses < 2;
    padTimer->setTimeoutUS(irqTiming ? (padActivePanelHz == 60u ? 20000 : 10000) : 200);
}
void padSubmit(const OriginalLegacySwapRequest *request, int slot = -1, unsigned stride = 0) {
    if (slot >= 0) padRecordQueueStats(request);
    __asm__ volatile("dsb sy" ::: "memory");
    padStart = mach_absolute_time();
    padPending = request;
    padCanceled = false;
    transferred = true;
    shadowValid = false;
    padLate = false;
    pendingSlot = slot;
    padPendingSlot1 = -1;
    padNextTail = slot < 0 && !padTailShown;
    padNextStride = stride;
    padNextStride1 = 0;
    padNextActive[0] = (slot >= 0);
    padNextActive[1] = false;
    padNextGeom[0] = padFullGeom;
    padNextGeom[1] = padFullGeom;
    OSSafeReleaseNULL(padNextView1);
    for (unsigned i = 0; i < 2; ++i) padFrame[i] = padRead(0x360ac + i * 0x1000);
    padProgram(padNextTail, slot >= 0 ? directSlots[slot].iova : 0, stride);
    padFinishSubmitCommon(request, slot >= 0);
}
void padSubmitLayers(const OriginalLegacySwapRequest *request, const bool active[2],
                     const int slots[2], const unsigned strides[2], const PadScanGeom geoms[2]) {
    padRecordQueueStats(request);
    __asm__ volatile("dsb sy" ::: "memory");
    padStart = mach_absolute_time();
    padPending = request;
    padCanceled = false;
    transferred = true;
    shadowValid = false;
    padLate = false;
    pendingSlot = active[0] ? slots[0] : -1;
    padPendingSlot1 = active[1] ? slots[1] : -1;
    padNextTail = false;
    padNextStride = active[0] ? strides[0] : 0u;
    padNextStride1 = active[1] ? strides[1] : 0u;
    padNextActive[0] = active[0];
    padNextActive[1] = active[1];
    padNextGeom[0] = geoms[0];
    padNextGeom[1] = geoms[1];
    const uint32_t addrs[2] = {
        (active[0] && slots[0] >= 0) ? directSlots[slots[0]].iova : 0u,
        (active[1] && slots[1] >= 0) ? directSlots[slots[1]].iova : 0u,
    };
    for (unsigned i = 0; i < 2; ++i) padFrame[i] = padRead(0x360ac + i * 0x1000);
    padProgramLayers(active, addrs, strides, geoms);
    padFinishSubmitCommon(request, true);
}
void padFillSwapDiag(uint32_t out[16], uint32_t exitCode, bool sampleHw) {
    const auto *pendReq = pendingSwapRequest();
    const auto *famCur = padFamilyCurrent();
    uint32_t fMs = 0;
    if (fenceSince) {
        uint64_t fNs = 0;
        absolutetime_to_nanoseconds(mach_absolute_time() - fenceSince, &fNs);
        fMs = static_cast<uint32_t>(fNs / 1000000ULL);
    }
    uint32_t fIssued = 0, fRet = 0;
    if (sampleHw) (void)opd2404_frame_fences(&fIssued, &fRet);
    out[0] = transferred ? 1u : 0u;
    out[1] = padPending ? 1u : 0u;
    out[2] = padActiveRequest ? 1u : 0u;
    out[3] = famCur ? ((famCur == padActiveRequest) ? 2u : 1u) : 0u;
    out[4] = pendReq ? ((pendReq == padPending) ? 2u : 1u) : 0u;
    out[5] = (pendReq && isValidated(pendReq)) ? 1u : 0u;
    out[6] = fenceFor ? ((fenceFor == pendReq) ? 2u : 1u) : 0u;
    out[7] = fMs;
    out[8] = padTimedRequest ? 1u : 0u;
    out[9] = (sampleHw && padDpu) ? padRead(0x16018) : 0u;
    out[10] = padLastFlushMask;
    out[11] = validatedCount();
    out[12] = exitCode;
    out[13] = (padValActive[0] ? 1u : 0u) | (padValActive[1] ? 2u : 0u) |
              (padCurActive[0] ? 4u : 0u) | (padCurActive[1] ? 8u : 0u) |
              (padBlanked ? 16u : 0u) | (padCustomMode ? 32u : 0u);
    out[14] = fenceTarget;
    out[15] = sampleHw ? fRet : fIssued;
}
void padUpdateLiveDiag(uint32_t exitCode) {
    padFillSwapDiag(padDpuDiag.liveSnap, exitCode, false);
}
void padRecordClearSnap() {
    ++padDpuDiag.clearCount;
    padFillSwapDiag(padDpuDiag.clearSnap, padDpuDiag.liveSnap[12], true);
}
void padRecordUnvalidatedHead(const OriginalLegacySwapRequest *request) {
    if (!request) return;
    ++padDpuDiag.unvalReqCount;
    const auto *bytes = reinterpret_cast<const unsigned char *>(request);
    memcpy(&padDpuDiag.unvalMeta[0], bytes + kRequestMasks, 4);
    memcpy(&padDpuDiag.unvalMeta[1], bytes + kRequestMasks + 4, 4);
    OSObject *surfaces[4] = {};
    memcpy(surfaces, bytes + kRequestSurfaces, sizeof(surfaces));
    padDpuDiag.unvalMeta[2] = (surfaces[0] ? 1u : 0u) | (surfaces[1] ? 2u : 0u) |
                              (surfaces[2] ? 4u : 0u) | (surfaces[3] ? 8u : 0u);
}
bool padAdoptUnvalidatedSwap(const OriginalLegacySwapRequest *request) {
    if (!request) return false;
    padRecordUnvalidatedHead(request);
    uint32_t width = 0, height = 0;
    getDisplayDimensions(&width, &height);
    const bool curScaled[2] = {
        padCurActive[0] && padGeomScaled(padCurGeom[0]),
        padCurActive[1] && padGeomScaled(padCurGeom[1]),
    };
    PadSwapPlan plan{};
    unsigned reason = 0;
    if (!padExtractSwap(request, width, height, padCurActive, curScaled, &plan, &reason)) {
        const auto *bytes = reinterpret_cast<const unsigned char *>(request);
        uint32_t upd = 0;
        memcpy(&upd, bytes + kRequestMasks, 4);
        OSObject *surfaces[4] = {};
        memcpy(surfaces, bytes + kRequestSurfaces, sizeof(surfaces));
        if (surfaces[0] || surfaces[1] || surfaces[2] || surfaces[3]) return false;
        plan = {};
        for (unsigned l = 0; l < 2; ++l) {
            const bool disableLayer = (((upd >> l) & 1u) != 0);
            plan.layers[l].active = disableLayer ? false : padCurActive[l];
            plan.layers[l].updated = disableLayer;
            plan.layers[l].scaled = plan.layers[l].active && curScaled[l];
        }
        plan.activeMask = (plan.layers[0].active ? 1u : 0u) | (plan.layers[1].active ? 2u : 0u);
        plan.blank = (plan.activeMask == 0);
        plan.singleFull = false;
    } else if (!plan.blank) {
        for (unsigned l = 0; l < 2; ++l) {
            if (!plan.layers[l].active || !plan.layers[l].updated) continue;
            OSObject *ls = plan.layers[l].surface;
            IOMemoryDescriptor *memory = ls ? native_legacy_surface_descriptor(ls) : nullptr;
            const uint32_t format = ls ? native_legacy_surface_format(ls) : 0;
            const uint32_t planes = ls ? native_legacy_surface_planes(ls) : 0;
            const uint64_t surfW = ls ? native_legacy_surface_width(ls) : 0;
            const uint64_t surfH = ls ? native_legacy_surface_height(ls) : 0;
            const uint64_t stride = padSurfaceStride(ls);
            const uint64_t alloc = ls ? native_legacy_surface_allocation(ls) : 0;
            const PadScanGeom &g = plan.layers[l].geom;
            const uint32_t reqW = plan.singleFull ? width : (g.sx + g.sw);
            const uint32_t reqH = plan.singleFull ? height : (g.sy + g.sh);
            const bool fmtOk = plan.singleFull ? nativeScanoutFormat(format, planes) :
                (nativeBgra(format, planes) && stride <= 0xffff && !(stride & 3) &&
                 stride * reqH <= UINT32_MAX && memory && memory->getLength() <= 8192ull * 4096);
            if (!ls || surfW < reqW || surfH < reqH || !fmtOk ||
                !memory || !memory->metaCast("IOMemoryDescriptor") ||
                !native_legacy_surface_bounds(reqW, reqH, stride, alloc, memory->getLength())) {
                return false;
            }
        }
    }
    const bool noNewerValidated = (validatedCount() == 0);
    addValidated(request);
    padStoreValidatedPlan(request, plan);
    if (noNewerValidated) {
        for (unsigned l = 0; l < 2; ++l) {
            padValActive[l] = plan.layers[l].active;
            padValScaled[l] = plan.layers[l].active && plan.layers[l].scaled;
        }
    }
    stat(0);
    note(1, -1, request);
    return true;
}
bool padTryMultiLayerSwap(const OriginalLegacySwapRequest *request, const PadSwapPlan &plan) {
    __atomic_fetch_add(&opd2404_dpu_detach_stats[44], 1u, __ATOMIC_RELAXED);
    if (!gpuBypass && !native_legacy_prepare_scanout()) {
        opd2404_dpu_detach_stats[45] = 1u;
        native_legacy_transfer_observed(kIOReturnNotReady, request, 0);
        padUpdateLiveDiag(21u);
        return true;
    }
    const bool dpuReady = padInitialize();
    if (!dpuReady || !padUseSlots || padBlanked) {
        opd2404_dpu_detach_stats[45] = 2u | ((dpuReady ? 1u : 0u) << 8) | ((padUseSlots ? 1u : 0u) << 9) | ((padBlanked ? 1u : 0u) << 10);
        native_legacy_transfer_observed(kIOReturnNotReady, request, 0);
        padUpdateLiveDiag(22u);
        if (padBlanked) finishTransfer(request, true);
        return true;
    }
    int slots[2] = {-1, -1};
    unsigned strides[2] = {0, 0};
    PadScanGeom geoms[2] = {padFullGeom, padFullGeom};
    IOMemoryMap *views[2] = {nullptr, nullptr};
    bool active[2] = {plan.layers[0].active, plan.layers[1].active};
    const uint64_t mappingStart = nowUs();
    uint64_t cleanUsTotal = 0;
    bool ok = true;
    uint32_t failCode = 0;
    for (unsigned l = 0; l < 2 && ok; ++l) {
        if (!active[l]) continue;
        if (!plan.layers[l].updated) {
            const int prevSlot = (l == 0) ? shownSlot : padShownSlot1;
            IOMemoryMap *prevView = (l == 0) ? padShownView : padShownView1;
            if (!padCurActive[l] || prevSlot < 0 || !prevView) {
                active[l] = false;
                continue;
            }
            slots[l] = prevSlot;
            strides[l] = padCurStride[l];
            geoms[l] = padCurGeom[l];
            prevView->retain();
            views[l] = prevView;
            continue;
        }
        OSObject *surf = plan.layers[l].surface;
        IOMemoryDescriptor *mem = native_legacy_surface_descriptor(surf);
        const uint64_t st = padSurfaceStride(surf);
        const uint64_t alloc = native_legacy_surface_allocation(surf);
        const PadScanGeom &g = plan.layers[l].geom;
        const uint32_t reqW = g.sx + g.sw, reqH = g.sy + g.sh;
        if (!mem || !mem->metaCast("IOMemoryDescriptor") ||
            !nativeBgra(native_legacy_surface_format(surf), native_legacy_surface_planes(surf)) ||
            st > 0xffff || (st & 3) || st * reqH > UINT32_MAX ||
            native_legacy_surface_width(surf) < reqW || native_legacy_surface_height(surf) < reqH ||
            !native_legacy_surface_bounds(reqW, reqH, st, alloc, mem->getLength())) {
            failCode = 4u | (l << 8);
            ok = false;
            break;
        }
        noteSurface(surf, mem);
        if (l == 1) padAllocSlot0 = slots[0];
        const int slot = directSlot(surf, mem);
        padAllocSlot0 = -1;
        if (slot < 0) { failCode = 5u | (l << 8); ok = false; break; }
        IOMemoryMap *view = padMapSource(mem, true);
        if (!view || !view->getVirtualAddress() || view->getLength() < alloc) {
            OSSafeReleaseNULL(view);
            failCode = 6u | (l << 8);
            ok = false;
            break;
        }
        const uint64_t began = nowUs();
        padCleanDirectScanout(request, slot, directSlots[slot].physical,
                              view->getVirtualAddress(), static_cast<unsigned>(st * reqH));
        cleanUsTotal += nowUs() - began;
        slots[l] = slot;
        strides[l] = static_cast<unsigned>(st);
        geoms[l] = g;
        views[l] = view;
    }
    opd2404_source_views[2] = static_cast<uint32_t>(nowUs() - mappingStart);
    opd2404_source_views[3] = static_cast<uint32_t>(cleanUsTotal);
    if (ok && !active[0] && !active[1]) {
        OSSafeReleaseNULL(views[0]);
        OSSafeReleaseNULL(views[1]);
        padDraw(nullptr, 0, 0, false);
        native_legacy_frame_observed(1, 0, 0, 0, 0, 0);
        stat(8);
        note(8, -1, request);
        padSubmit(request);
        return true;
    }
    if (!ok || (active[0] && active[1] && padGeomScaled(geoms[0]) && padGeomScaled(geoms[1]))) {
        opd2404_dpu_detach_stats[45] = failCode ? failCode : 7u;
        OSSafeReleaseNULL(views[0]);
        OSSafeReleaseNULL(views[1]);
        native_legacy_transfer_observed(kIOReturnNoMemory, request, 0);
        finishTransfer(request, true);
        return true;
    }
    const bool cursorOnly = !plan.layers[0].updated && active[0] && slots[0] >= 0 && slots[0] == shownSlot &&
                            (!active[1] || padShownSlot1 < 0 || slots[1] == padShownSlot1);
    if (cursorOnly) {
        const uint32_t addrs[2] = {
            directSlots[slots[0]].iova,
            (active[1] && slots[1] >= 0) ? directSlots[slots[1]].iova : 0u,
        };
        padProgramLayers(active, addrs, strides, geoms);
        padShadowFlushMask |= padLastFlushMask;
        padCurActive[1] = active[1];
        padCurGeom[1] = geoms[1];
        padCurStride[1] = active[1] ? strides[1] : 0u;
        OSSafeReleaseNULL(views[0]);
        if (active[1] && padShownSlot1 < 0 && slots[1] >= 0) {
            padShownSlot1 = slots[1];
            OSSafeReleaseNULL(padShownView1);
            padShownView1 = views[1];
            views[1] = nullptr;
        } else {
            OSSafeReleaseNULL(views[1]);
        }
        padArmVblank();
        native_legacy_transfer_observed(kIOReturnSuccess, request, 12000 * padHeight);
        finishTransfer(request, true);
        return true;
    }
    OSSafeReleaseNULL(padNextView);
    OSSafeReleaseNULL(padNextView1);
    padNextView = views[0];
    padNextView1 = views[1];
    countFormat(5);
    padSubmitLayers(request, active, slots, strides, geoms);
    return true;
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
    if ((padRead(0x16018) & padLastFlushMask) || frame[0] == padFrame[0] || frame[1] == padFrame[1]) {
        if (ns > 50000000 && !padLate) { ++opd2404_flip_stats[3]; padLate = true; }
        unsigned retryUs = padLate ? 16000 : 200;
        if (!padLate && frame[0] == padFrame[0] && frame[1] == padFrame[1] &&
            opd2404_panel_mode[1] == 120) {
            // Both INTFs scan the stock 2356-line mode. Sleep through the
            // middle of a scan instead of waking the IOKit loop every 200 us.
            const unsigned left = padRead(0x360b0) & 0xffff;
            const unsigned right = padRead(0x370b0) & 0xffff;
            const unsigned later = left > right ? left : right;
            const unsigned activeLines = (padActivePanelHz == 60u) ? padSlowLines : padFastLines;
            const unsigned frameUs = (padActivePanelHz == 60u) ? 16667u : 8333u;
            if (left && right && later < activeLines &&
                later - (left < right ? left : right) <= 16) {
                const unsigned untilUs = (activeLines - later) * frameUs / activeLines;
                if (untilUs > 1000) retryUs = untilUs > 4000 ? 3200 : untilUs - 800;
            }
        }
        padTimer->setTimeoutUS(retryUs);
        return;
    }
    padShadowFlushMask = 0u;
    padTailShown = padNextTail;
    shownSlot = pendingSlot;
    pendingSlot = -1;
    padShownSlot1 = padPendingSlot1;
    padPendingSlot1 = -1;
    padCurActive[0] = padNextActive[0];
    padCurActive[1] = padNextActive[1];
    padCurGeom[0] = padNextGeom[0];
    padCurGeom[1] = padNextGeom[1];
    padCurStride[0] = padNextStride;
    padCurStride[1] = padNextStride1;
    OSSafeReleaseNULL(padShownView);
    padShownView = padNextView;
    padNextView = nullptr;
    OSSafeReleaseNULL(padShownView1);
    padShownView1 = padNextView1;
    padNextView1 = nullptr;
    const bool anyDirect = (shownSlot >= 0 || padShownSlot1 >= 0);
    if (padShownView && padCurStride[0] >= 12000 && padShownView->getLength() >= uint64_t(padCurStride[0]) * 2060ULL) {
        const auto *base = reinterpret_cast<const uint8_t *>(padShownView->getVirtualAddress());
        const unsigned st = padCurStride[0];
        padDpuDiag.pixMeta[2] = st;
        padDpuDiag.pixMeta[3] = static_cast<uint32_t>(padShownView->getLength());
        auto rdPix = [&](unsigned x, unsigned y) -> uint32_t {
            uint32_t v = 0;
            memcpy(&v, base + uint64_t(y) * st + uint64_t(x) * 4u, 4);
            return v;
        };
        padDpuDiag.pixels[0] = rdPix(1500, 100);
        padDpuDiag.pixels[1] = rdPix(1500, 500);
        padDpuDiag.pixels[2] = rdPix(1500, 1059);
        padDpuDiag.pixels[3] = rdPix(1500, 1060);
        padDpuDiag.pixels[4] = rdPix(1500, 1500);
        padDpuDiag.pixels[5] = rdPix(1500, 2050);
        padDpuDiag.pixels[6] = rdPix(500, 1500);
        padDpuDiag.pixels[7] = rdPix(2500, 1500);
    }
    const bool simpleSnap = (shownSlot >= 0 && padShownSlot1 < 0 && padShownView && !padCustomMode);
    opd2404_scanout_latched(padTailShown ? padChunkBase : nullptr,
                            simpleSnap ? padCurStride[0] : padPitch,
                            simpleSnap ? padShownView->getVirtualAddress() : 0);
    if (anyDirect) {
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
    const bool count = anyDirect && !padBlanked && opd2404_panel_mode[1] == 120;
    // Keep the registry snapshot coherent without acquiring the framebuffer
    // gate in a property callback. No register I/O happens inside this update.
    const uint32_t generation = __atomic_load_n(&padScanoutGeneration, __ATOMIC_RELAXED);
    if (anyDirect) {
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
    if (anyDirect) __atomic_store_n(&padScanoutGeneration, generation + 2u, __ATOMIC_RELEASE);
    padHaveDirectCounter = count;
    padMeasuredSwap = nullptr;
    ++opd2404_flip_stats[2];
    padLastLatchUs = nowUs();
    padLastLatchAbs = mach_absolute_time();
    opd2404_flip_stats[4] = static_cast<uint32_t>(ns / 1000);
    auto *request = padPending;
    padPending = nullptr;
    padAutoHzObserveSwap(padLastLatchAbs);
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
    if (padReady && (padPending || padTailShown || shownSlot >= 0 || padShownSlot1 >= 0 || padCustomMode)) padProgram(false);
    if (padUseSlots) {
        const bool idle = (shownSlot < 0 && pendingSlot < 0 && padShownSlot1 < 0 && padPendingSlot1 < 0) || padWaitBootLatch();
        for (unsigned i = 0; i < kDirectSlots; ++i) {
            auto &slot = directSlots[i];
            if (!slot.memory || (!idle && (int(i) == shownSlot || int(i) == pendingSlot ||
                                           int(i) == padShownSlot1 || int(i) == padPendingSlot1))) continue;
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
    OSSafeReleaseNULL(padShownView1);
    OSSafeReleaseNULL(padNextView1);
    padShownSlot1 = padPendingSlot1 = padAllocSlot0 = -1;
    padCurActive[0] = padCurActive[1] = false;
    padNextActive[0] = padNextActive[1] = false;
    padValActive[0] = padValActive[1] = false;
    padValScaled[0] = padValScaled[1] = false;
    padClearValidatedPlans();
    padDmaInited = padDmaWasActive = padVigWasOnTop = padCustomMode = false;
    padShadowFlushMask = 0u;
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
    for (unsigned i = 0; i < 2; ++i) {
        OSSafeReleaseNULL(padDsiHostMap[i]);
        padDsiHost[i] = nullptr;
    }
    OSSafeReleaseNULL(padDpuMap);
    if (padHalfRow) { IOFreeData(padHalfRow, 12000); padHalfRow = nullptr; }
}
