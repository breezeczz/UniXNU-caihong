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
unsigned padRecoveryStage = 0;
bool padBlanked = false;
bool padUseSlots = false, padNextTail = false;
bool padSlotUncached[8] = {};
IOMemoryDescriptor *padSlotCompMem[8] = {};
uint64_t padSlotIosPa0[8] = {};
uint64_t padSlotMid[8] = {}, padSlotLast[8] = {};
uint32_t padSlotPages[8] = {};
uint64_t padSlotMapping[8] = {};
IOMemoryMap *padShownView = nullptr, *padNextView = nullptr;
IOMemoryMap *padShownView1 = nullptr, *padNextView1 = nullptr;
int padShownSlot1 = -1, padPendingSlot1 = -1;
uint32_t padAllocating = 0;
uint32_t padReservedSlots = 0;
uint32_t padScanningSlots = 0, padArmedSlots = 0;
const OriginalLegacySwapRequest *padReservedFor = nullptr;
const OriginalLegacySwapRequest *padDeferredFence = nullptr;
int padExtraShown[2] = {-1,-1}, padExtraPending[2] = {-1,-1};
IOMemoryMap *padExtraView[2] = {}, *padExtraNext[2] = {};
unsigned padExtraStride[2] = {};
bool padSlotPinned(int k) const {
    if (k == shownSlot || k == pendingSlot || k == padShownSlot1 || k == padPendingSlot1) return true;
    for (unsigned j=0; j<2; ++j)
        if (k == padExtraShown[j] || k == padExtraPending[j]) return true;
    return ((padAllocating | padReservedSlots | padScanningSlots | padArmedSlots) & (1u << k)) != 0;
}
void padPublishScanoutKeys() {
    const uint32_t current=padScanningSlots|padArmedSlots|padReservedSlots;
    uint32_t added=current & ~__atomic_load_n(&padScanMask,__ATOMIC_RELAXED);
    while (added) {
        const unsigned i=__builtin_ctz(added);
        added&=added-1;
        auto &s=padScanKeys[i];
        if (__atomic_load_n(&s.mapping,__ATOMIC_RELAXED)==padSlotMapping[i]) continue;
        __atomic_store_n(&s.mapping,0,__ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        __atomic_store_n(&s.first,directSlots[i].physical,__ATOMIC_RELAXED);
        __atomic_store_n(&s.middle,padSlotMid[i],__ATOMIC_RELAXED);
        __atomic_store_n(&s.last,padSlotLast[i],__ATOMIC_RELAXED);
        __atomic_store_n(&s.iova,directSlots[i].iova,__ATOMIC_RELAXED);
        __atomic_store_n(&s.pages,padSlotPages[i],__ATOMIC_RELAXED);
        __atomic_store_n(&s.mapping,padSlotMapping[i],__ATOMIC_RELEASE);
    }
    __atomic_store_n(&padScanMask,current,__ATOMIC_RELEASE);
}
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
IOInterruptEventSource *padVblankIrqSource = nullptr;
IOInterruptEventSource *padWbIrqSource = nullptr;
IOTimerEventSource *padTimedTimer = nullptr;
const OriginalLegacySwapRequest *padTimedRequest = nullptr;
IOInterruptEventSource *padFenceSource = nullptr;
IOCommandGate *padFenceGate = nullptr;
IOCommandGate *padHzGate = nullptr;
IOTimerEventSource *padAutoHzTimer = nullptr;
IOInterruptEventSource *padAutoWakeSource = nullptr;
IOMemoryMap *padDsiHostMap[2] = {};
volatile uint32_t *padDsiHost[2] = {};
uint32_t padDsiSavedDb[2] = {};
unsigned padActivePanelHz = 120;
uint64_t padAutoLastSwapNs = 0, padAutoWinStartNs = 0;
uint64_t padAutoDtRing[12] = {};
unsigned padAutoDtHead = 0, padAutoDtCount = 0;
uint32_t padAutoWinSwaps = 0, padAutoFastStreak = 0;
bool padInFenceAction = false;
uint64_t padLastNotify = 0, padLastHwNotify = 0;
uint64_t padLastLatchAbs = 0, padLastHwVblankAbs = 0;
pad_timed_present::PeriodEstimator padPeriodEst{};
uint32_t padVblankMisses = 0;
using PadScanGeom = pad_dpu::Geometry;
static constexpr unsigned kPadLayers = pad_dpu::maxLayers;
#include "PadDpuVideo.inc"
static constexpr PadScanGeom padFullGeom{0, 0, padWidth, padHeight, 0, 0, padWidth, padHeight};
static constexpr unsigned padDmaPipeMask = (1u << 11) | (1u << 12) | (1u << 24) | (1u << 25);
struct PadSwapLayer {
    bool active;
    bool updated;
    bool scaled;
    uint8_t flip; // BIT(0)=FLIP_LR, BIT(1)=FLIP_UD
    OSObject *surface;
    PadScanGeom geom;
    pad_dpu::Video video;
};
struct PadSwapPlan {
    PadSwapLayer layers[kPadLayers];
    uint32_t activeMask;
    uint32_t background;
    bool singleFull;
    bool blank;
};
uint32_t padCtlLayerSaved[4] = {};
uint32_t padQseedOpSaved[4] = {};
uint32_t padOpModeSaved[4] = {};
uint32_t padFetchCfgSaved[4] = {};
uint32_t padQseedVersion = 0;
uint32_t padVig1OutXy = 0;
bool padDmaInited = false;
bool padDmaWasActive = false;
bool padVigWasOnTop = false;
bool padCustomMode = false;
bool padVigWasUbwc = false;
bool padDmaWasUbwc = false;
bool padCurUbwc = false;
bool padNextUbwc = false;
using PadUbwcScanInfo = pad_dpu::Ubwc;
bool padLayoutLatched=false, padLayoutQueued=false;
uint32_t padRegWrites=0;
PadUbwcScanInfo padCurUbwcInfo[kPadLayers] = {};
PadUbwcScanInfo padNextUbwcInfo[kPadLayers] = {};
PadUbwcScanInfo padSlotUbwc[8] = {};
bool padCurActive[kPadLayers] = {};
bool padNextActive[kPadLayers] = {};
PadScanGeom padCurGeom[kPadLayers] = {padFullGeom, padFullGeom};
PadScanGeom padNextGeom[kPadLayers] = {padFullGeom, padFullGeom};
unsigned padCurStride[kPadLayers] = {};
bool padValActive[kPadLayers] = {};
bool padValScaled[kPadLayers] = {};
PadScanGeom padValGeom[kPadLayers] = {};
    bool padVigWasExtFmt = false;
    uint32_t padPipeCpMask = 0u; // bits 0..3 = VIG0..3, 4..9 = DMA0..5 with non-zero UCSC/FP16
    uint32_t padPipeFlipMask = 0u; // bits 0..3 = VIG0..3, 4..9 = DMA0..5 with FLIP_LR/FLIP_UD
    uint32_t padCurFormat[kPadLayers] = {}, padNextFormat[kPadLayers] = {};
    uint8_t padCurTransfer[kPadLayers] = {}, padNextTransfer[kPadLayers] = {};
    uint8_t padCurFlip[kPadLayers] = {}, padNextFlip[kPadLayers] = {}, padValFlip[kPadLayers] = {};
    uint32_t padCurBg = 0u, padNextBg = 0u, padAppliedBg = 0u, padDimArgb = 0u;
    bool padDma45Inited = false;
    uint32_t padUsedPipeMask = 0xfu, padUsedMrMask = 0u;
    pad_dpu::rm::Plan padCurPlan{};
    pad_dpu::Video padCurVideo[kPadLayers] = {}, padNextVideo[kPadLayers] = {}, padValVideo[kPadLayers] = {};
uint32_t padCscMask = 0;
void padDropExtraLayers() {
    padLayoutQueued=padLayoutLatched=false;
    for (unsigned l=2; l<kPadLayers; ++l) {
        unsigned j=l-2;
        OSSafeReleaseNULL(padExtraView[j]);
        OSSafeReleaseNULL(padExtraNext[j]);
        padExtraShown[j] = padExtraPending[j] = -1;
        padCurActive[l] = padNextActive[l] = padValActive[l] = false;
        padCurVideo[l] = padNextVideo[l] = padValVideo[l] = {};
        padCurFormat[l] = padNextFormat[l] = 0u;
        padCurTransfer[l] = padNextTransfer[l] = 0u;
        padCurFlip[l] = padNextFlip[l] = padValFlip[l] = 0u;
    }
    padAllocating = 0;
}
static void padBuildRmCaps(const bool *active, const PadScanGeom *geom, const pad_dpu::Video *video,
                           const PadUbwcScanInfo *ubwc, const uint32_t *fmt, const uint8_t *tr,
                           const uint8_t *flip, pad_dpu::rm::LayerCaps (&caps)[kPadLayers]) {
    for (unsigned l = 0; l < kPadLayers; ++l) {
        if (!active[l] || geom[l].scaled() || video[l].enabled()) { caps[l] = {false}; continue; }
        const bool isUbwc = ubwc && ubwc[l].active;
        const bool isFp16 = fmt && fmt[l] == 0x52476841u;
        const bool hasTr = tr && tr[l] != 0u;
        const bool hasFlip = flip && (flip[l] & 3u) != 0u;
        caps[l] = {!isUbwc && !isFp16 && !hasTr && !hasFlip};
    }
}
bool padPlanRoute(PadSwapPlan &plan) const {
    bool active[kPadLayers]{};
    PadScanGeom geoms[kPadLayers]{};
    pad_dpu::Video video[kPadLayers]{};
    uint8_t flips[kPadLayers]{};
    for (unsigned l=0; l<kPadLayers; ++l) {
        active[l] = plan.layers[l].active;
        geoms[l] = plan.layers[l].geom;
        video[l] = plan.layers[l].video;
        flips[l] = plan.layers[l].flip;
    }
    pad_dpu::rm::LayerCaps caps[kPadLayers]{};
    padBuildRmCaps(active, geoms, video, nullptr, nullptr, nullptr, flips, caps);
    pad_dpu::rm::Plan rp{};
    if (!pad_dpu::rm::allocate(active, geoms, video, caps, !opd2404_dpu_rm_dp_active(),
                               padVig1OutXy == 750u, rp)) {
        padDpuCount(padDpuPerf.noRoute);
        return false;
    }
    plan.activeMask = rp.activeMask;
    plan.blank = !plan.activeMask;
    plan.singleFull = rp.activeMask == 1 && plan.layers[0].updated &&
                      !video[0].enabled() && geoms[0] == padFullGeom && flips[0] == 0u;
    return true;
}
void padRememberValidated(const PadSwapPlan &plan) {
    for (unsigned l=0; l<kPadLayers; ++l) {
        padValActive[l] = plan.layers[l].active;
        padValScaled[l] = padValActive[l] && plan.layers[l].scaled;
        padValGeom[l] = plan.layers[l].geom;
        padValVideo[l] = plan.layers[l].video;
        padValFlip[l] = plan.layers[l].flip;
    }
}
uint32_t padLastFlushMask = padPipeMask;
uint32_t padShadowFlushMask = 0;
static constexpr unsigned kPadValidatedSlots = 32;
// Keep the IOKit object below KALLOC_SAFE_ALLOC_SIZE. The array
// outlives all swap cancellations and is released only by free().
PadSwapPlan *padValidatedPlans = nullptr;
bool padPreparePlans() {
    if (!padValidatedPlans)
        padValidatedPlans = static_cast<PadSwapPlan *>(IOMallocZero(sizeof(PadSwapPlan)*kPadValidatedSlots));
    return padValidatedPlans && padEnsureValLock() && padPrepareColor();
}
void padFreePlans() {
    if (padColor) IOFree(padColor, sizeof(PadColor));
    padColor = nullptr;
    if (padValidatedPlans) IOFree(padValidatedPlans, sizeof(PadSwapPlan)*kPadValidatedSlots);
    padValidatedPlans = nullptr;
}
bool padValidatedPlanValid[kPadValidatedSlots] = {};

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
    if (!padValidatedPlans) return;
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
    padDeferredFence=nullptr;
    padReleaseReservations();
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
    for (unsigned l = 0; l < kPadLayers; ++l) {
        if (!plan.layers[l].updated) {
            plan.layers[l].active = padCurActive[l];
            plan.layers[l].geom = padCurGeom[l];
            plan.layers[l].video = padCurVideo[l];
            plan.layers[l].flip = padCurFlip[l];
            plan.layers[l].scaled = padCurActive[l] && padGeomScaled(padCurGeom[l]);
        }
    }
    if (!padPlanRoute(plan)) {
        // The speculative predecessor may have been cancelled. Recheck
        // under the gate and refuse rather than using stale pipe choices.
        plan.singleFull = false;
        plan.blank = false;
    }
    return plan;
}

static bool padGeomScaled(const PadScanGeom &g) {
    return g.sw != g.dw || g.sh != g.dh;
}

void padSyncValidatedState() {
    for (unsigned l = 0; l < kPadLayers; ++l) {
        padValActive[l] = padCurActive[l];
        padValGeom[l] = padCurGeom[l];
        padValVideo[l] = padCurVideo[l];
        padValScaled[l] = padCurActive[l] && padGeomScaled(padCurGeom[l]);
    }
}

static bool padDetachEnabled() {
    unsigned enabled = 1;
    PE_parse_boot_argn("opd2404-dpu-detach", &enabled, sizeof(enabled));
    return enabled != 0;
}

bool padExtractSwap(const OriginalLegacySwapRequest *request, uint32_t dispW, uint32_t dispH,
                           const bool prevActive[kPadLayers], const bool prevScaled[kPadLayers],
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
    if (!padDetachEnabled() && (surfaces[2] || surfaces[3])) {
        if (outReason) *outReason = 2;
        return false;
    }
    plan.background = background;
    bool optionsOk = true;
    for (unsigned offset = kRequestOptions; offset <= kRequestOptions + 8; offset += 4)
        optionsOk = optionsOk && word(offset) == 0;
    if (!dispW || !dispH || !optionsOk || word(kRequestDims) != dispW || word(kRequestDims + 4) != dispH) {
        if (outReason) *outReason = 3;
        return false;
    }
    const bool detach = padDetachEnabled();
    for (unsigned l = 0; l < kPadLayers; ++l) {
        const bool upd = ((updated >> l) & 1U) != 0;
        if (!upd) {
            plan.layers[l].active = prevActive[l];
            plan.layers[l].updated = false;
            plan.layers[l].scaled = prevActive[l] && prevScaled[l];
            plan.layers[l].geom = prevActive == padCurActive ? padCurGeom[l] : padValGeom[l];
            plan.layers[l].video = prevActive == padCurActive ? padCurVideo[l] : padValVideo[l];
            plan.layers[l].flip = prevActive == padCurActive ? padCurFlip[l] : padValFlip[l];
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
        if (l && !detach) {
            if (outReason) *outReason = 2;
            return false;
        }
        const uint32_t layerFlags = word(0x268u + l * 4u);
        uint8_t decodedFlip = 0u;
        if (!pad_dpu::decodeIomfbTransform(layerFlags, decodedFlip)) {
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
            if (g.sx > 16384u || g.sy > 16384u || g.sw > 16384u - g.sx || g.sh > 16384u - g.sy ||
                g.dw > g.sw * 4u || g.sw > g.dw * 4u || g.dh > g.sh * 4u || g.sh > g.dh * 4u) {
                if (outReason) *outReason = 3;
                return false;
            }
        }
        plan.layers[l].active = true;
        plan.layers[l].surface = surf;
        plan.layers[l].geom = g;
        plan.layers[l].scaled = padGeomScaled(g);
        plan.layers[l].flip = decodedFlip;
        const uint32_t fmt = native_legacy_surface_format(surf);
        const bool isVideo = pad_dpu::videoFormat(fmt);
        // SM8650 DPU 10.0 hardware guard: combining QSEED3/SW_PIX_EXT (scaled RGB or YUV)
        // with SSPP FLIP_LR/FLIP_UD + UBWC can wedge CTL0_FLUSH (verified on v516 SCALED_HFLIP).
        // Keep unscaled H/V/180 hardware flip active and let WindowServer composite scaled+flip.
        if ((plan.layers[l].scaled || isVideo) && plan.layers[l].flip) {
            if (outReason) *outReason = 3;
            return false;
        }
        if (isVideo && (!detach || !padReadVideo(surf, fmt, g, plan.layers[l].video))) {
            if (outReason) *outReason = 4;
            return false;
        }
    }
    if (!padPlanRoute(plan) || (plan.blank && !(updated & known))) {
        if (outReason) *outReason = 3;
        return false;
    }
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
    return vsyncInterval;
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
void padHandleVblankWork(uint64_t edge, uint64_t continuous) {
    if (padBlanked || !padDisplayBusLive()) return;
    padVblankMisses = 0;
    padVerifyAsyncHz();
    padObserveVblankPeriod(edge);
    padNoteSwapInfoTime(edge);
    padLatch();
    if (padTimedRequest) {
        padTimedRequest = nullptr;
        if (padTimedTimer) padTimedTimer->cancelTimeout();
        kickSwapQueue();
    }
    const uint64_t period = padEffectivePeriod();
    if (vsyncTimer && !padBlanked && vsyncWanted() &&
        mach_absolute_time() - edge < period) padLastHwNotify = edge;
    if (edge == padLastHwNotify &&
        edge > padLastNotify && edge - padLastNotify >= period * 3 / 4) {
        padLastNotify = edge;
        native_legacy_vsync_notify(this, edge, continuous, period);
        native_legacy_vsync_observed(1, padActivePanelHz ? padActivePanelHz : vsyncHz);
        ++opd2404_vblank_stats[3];
    }
    padArmVblank();
}
static void padVblankIrqFired(OSObject *owner, IOInterruptEventSource *sender, int) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    ++opd2404_vblank_stats[2];
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    const bool valid = padVblank.irqSource == sender && padVblank.active && !padVblank.failed && !padVblank.suspended;
    const uint64_t edge = padVblank.absolute, continuous = padVblank.continuous;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    if (!valid) return;
    self->padHandleVblankWork(edge, continuous);
}
static void padWbIrqFired(OSObject *owner, IOInterruptEventSource *, int) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    if (self->padHzGate && self->padWbYield) {
        __atomic_fetch_add(&padIrqDiag.wbWake, 1u, __ATOMIC_RELAXED);
        self->padHzGate->commandWakeup(&self->padWbYield);
    }
}
static void padVblankFired(OSObject *owner, IOTimerEventSource *sender) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    ++opd2404_vblank_stats[2];
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    const bool valid = padVblank.source == sender && padVblank.active && !padVblank.failed && !padVblank.suspended;
    const uint64_t edge = padVblank.absolute, continuous = padVblank.continuous;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    if (!valid) return;
    self->padHandleVblankWork(edge, continuous);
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
    padVblank.registerMap = padDpuMap;
    const bool registered = padVblank.registered;
    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
    if (auto *vsIrq = IOInterruptEventSource::interruptEventSource(this, &NativeLegacyDisplay::padVblankIrqFired)) {
        if (loop->addEventSource(vsIrq) == kIOReturnSuccess) {
            if (loop->getThread()) {
                vsIrq->enable();
                state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
                padVblank.irqSource = padVblankIrqSource = vsIrq;
                IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
            } else {
                loop->removeEventSource(vsIrq);
            }
        }
        if (!padVblankIrqSource) vsIrq->release();
    }
    if (auto *wbIrq = IOInterruptEventSource::interruptEventSource(this, &NativeLegacyDisplay::padWbIrqFired)) {
        if (loop->addEventSource(wbIrq) == kIOReturnSuccess) {
            if (loop->getThread()) {
                wbIrq->enable();
                state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
                padVblank.wbIrqSource = padWbIrqSource = wbIrq;
                IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
            } else {
                loop->removeEventSource(wbIrq);
            }
        }
        if (!padWbIrqSource) wbIrq->release();
    }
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
    if (!padAutoWakeSource) {
        if (auto *aw = IOInterruptEventSource::interruptEventSource(this, &NativeLegacyDisplay::padAutoWakeFired)) {
            if (loop->addEventSource(aw) == kIOReturnSuccess) {
                if (loop->getThread()) {
                    aw->enable();
                    state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
                    padVblank.autoWakeSource = padAutoWakeSource = aw;
                    IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
                } else loop->removeEventSource(aw);
            }
            if (!padAutoWakeSource) aw->release();
        }
    }
    if (!padAutoHzTimer) {
        if (auto *t = IOTimerEventSource::timerEventSource(this, &NativeLegacyDisplay::padAutoHzIdleFired)) {
            if (loop->addEventSource(t) == kIOReturnSuccess) {
                padAutoHzTimer = t;
                // Default ON (1 = real-Mac ProMotion 30-120 Hz); override via opd2404-panel-auto-hz=0.
                unsigned autoEn = 1;
                PE_parse_boot_argn("opd2404-panel-auto-hz", &autoEn, sizeof(autoEn));
                const int aMode = (autoEn >= 2u) ? 2 : (autoEn ? 1 : 0);
                __atomic_store_n(&opd2404_panel_auto_hz, aMode, __ATOMIC_RELEASE);
                if (aMode) {
                    native_legacy_set_refresh_properties(this);
                    padAutoHzTimer->setTimeoutMS(1000);
                }
            } else {
                t->release();
            }
        }
    }
    opd2404_vblank_stats[0] = 2;
    {
        const uint32_t urMask = padIntfUnderrun[1] | padIntfUnderrun[2];
        const auto st = IOSimpleLockLockDisableInterrupt(padVblank.lock);
        if (padVblank.regs && !(padVblank.regs[0x1010 / 4] & urMask))
            padSetUnderrunIrqLocked(urMask, true);
        IOSimpleLockUnlockEnableInterrupt(padVblank.lock, st);
    }
    padArmVblank();
    if (padExtIrq.active) opd2404_ext_vblank_enable(true);
}
void padStopVblank() {
    if (!padVblankSource) return;
    const auto state = IOSimpleLockLockDisableInterrupt(padVblank.lock);
    if (padVblank.registered) armcpu_spi_mask(padDisplayIntid, true);
    if (!padVblank.suspended) {
        padSetVblankLocked(false);
        padSetUnderrunIrqLocked(padAllUnderrun, false);
        if (padVblank.regs && padVblank.wbDoneMask) {
            padVblank.regs[0x1010 / 4] = padVblank.regs[0x1010 / 4] & ~padVblank.wbDoneMask;
            padVblank.regs[0x1018 / 4] = padVblank.wbDoneMask;
        }
    }
    padVblank.wbDoneMask = padVblank.wbDoneSeen = 0u;
    padVblank.wbIrqSource = nullptr;
    padClearGpuWaitLocked();
    padVblank.fenceSource = nullptr;
    padVblank.fenceGate = nullptr;
    padVblank.fenceLoop = nullptr;
    padVblank.fenceDisplay = nullptr;
    padVblank.hzGate = nullptr;
    padVblank.hzDisplay = nullptr;
    padVblank.autoWakeSource = nullptr;
    padVblank.source = nullptr;
    padVblank.irqSource = nullptr;
    padVblank.regs = nullptr;
    padVblank.registerMap = nullptr;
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
    if (padAutoWakeSource) {
        padAutoWakeSource->disable();
        getWorkLoop()->removeEventSource(padAutoWakeSource);
        OSSafeReleaseNULL(padAutoWakeSource);
    }
    if (padFenceSource) {
        padFenceSource->disable();
        getWorkLoop()->removeEventSource(padFenceSource);
        OSSafeReleaseNULL(padFenceSource);
    }
    if (padWbIrqSource) {
        padWbIrqSource->disable();
        getWorkLoop()->removeEventSource(padWbIrqSource);
        OSSafeReleaseNULL(padWbIrqSource);
    }
    if (padVblankIrqSource) {
        padVblankIrqSource->disable();
        getWorkLoop()->removeEventSource(padVblankIrqSource);
        OSSafeReleaseNULL(padVblankIrqSource);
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

// A writer that acquired the GPU lock before this publication is included
// in the following fence snapshot. Later writers see the reservation when
// resolving the manifest under that same lock. Never hold the display gate
// while sleeping for a producer to finish.
void padReserveScanout(const OriginalLegacySwapRequest *request, const PadSwapPlan &plan) {
    if (padReservedFor && padReservedFor!=request) padReleaseReservations();
    if (padReservedSlots || padPending) return;
    for (unsigned l=0;l<kPadLayers;++l) {
        const auto &layer=plan.layers[l];
        if (!layer.active || !layer.updated || layer.video.enabled() ||
            !layer.surface) continue;
        const bool scaled=layer.geom.scaled();
        auto *mem=native_legacy_surface_descriptor(layer.surface);
        if (!mem || !mem->metaCast("IOMemoryDescriptor")) continue;
        int slot=-1;
        if (scaled) {
            slot=directSlot(layer.surface,mem);
        } else {
            // Also protect unscaled direct-scanout RGB surfaces backed by a UBWC4
            // companion (e.g. 3000x2030/3000x2120 'BGRA' app swapchains). Avoid
            // premature slot allocation for WindowServer's in-place '&BGA' desktop.
            for (unsigned k=0;k<kDirectSlots;++k) {
                if (directSlots[k].surface==layer.surface && directSlots[k].memory==mem &&
                    (!&opd2404_ubwc_companion_matches ||
                     opd2404_ubwc_companion_matches(padSlotIosPa0[k],padSlotCompMem[k],padSlotUbwc[k].active))) {
                    slot=int(k);
                    break;
                }
            }
            if (slot<0 && native_legacy_surface_format(layer.surface)==0x42475241u)
                slot=directSlot(layer.surface,mem);
        }
        if (slot<0 || (!scaled && !padSlotCompMem[slot])) continue;
        padReservedFor=request;
        padReservedSlots|=1u<<slot;
        __atomic_store_n(padPlaneUse.preparing+l,directSlots[slot].physical,__ATOMIC_RELEASE);
        padDpuCount(padPlaneUse.reserved);
    }
    padPublishScanoutKeys();
}
void padReleaseReservations() {
    if (!padReservedSlots) { padPublishScanoutKeys(); return; }
    bool canceled=false;
    for (unsigned l=0;l<kPadLayers;++l) {
        const auto key=__atomic_exchange_n(padPlaneUse.preparing+l,0,__ATOMIC_ACQ_REL);
        if (key && key!=__atomic_load_n(padPlaneUse.next+l,__ATOMIC_ACQUIRE)) {
            padDpuCount(padPlaneUse.canceled);
            canceled=true;
        }
    }
    padReservedSlots=0;
    padReservedFor=nullptr;
    padPublishScanoutKeys();
    if (canceled && opd2404_scanout_released) opd2404_scanout_released();
}

// Slots pin the exact pages currently visible to the DPU, including a
// compressed companion. Do not infer an address from an unwired descriptor.
// New surfaces, partial aliases and incomplete manifests use the old path.
bool padProducerFences(const OriginalLegacySwapRequest *request, uint32_t *issued, uint32_t *retired,
                       bool &busy) {
    busy=false;
    if (!&opd2404_surface_fences || !padUseSlots || padBlanked) {
        padDpuCount(padDpuPerf.noSurface);
        return false;
    }
    PadSwapPlan plan{};
    if (!padCopyValidatedPlan(request, &plan) || plan.blank) {
        padDpuCount(padDpuPerf.noPlan);
        return false;
    }
    padReserveScanout(request,plan);
    PadDpuSurface keys[kPadLayers] = {};
    unsigned n = 0;
    for (const auto &layer : plan.layers) {
        if (!layer.updated || !layer.active) continue;
        bool found = false;
        uint32_t *miss=&padDpuPerf.newSlot;
        for (unsigned k = 0; k < kDirectSlots; ++k) {
            const auto &slot = directSlots[k];
            if (slot.surface != layer.surface) continue;
            miss=&padDpuPerf.descriptor;
            if (!slot.memory || !slot.iova ||
                slot.memory != native_legacy_surface_descriptor(layer.surface)) continue;
            miss=&padDpuPerf.companion;
            if (!&opd2404_ubwc_companion_matches ||
                !opd2404_ubwc_companion_matches(padSlotIosPa0[k], padSlotCompMem[k], padSlotUbwc[k].active))
                continue;
            keys[n] = {slot.physical,padSlotMid[k],padSlotLast[k],slot.iova,padSlotPages[k],padSlotMapping[k]};
            ++n;
            found = true;
            break;
        }
        if (!found) { padDpuCount(*miss); return false; }
    }
    uint32_t status = 0;
    if (!n) { padDpuCount(padDpuPerf.empty); return false; }
    if (!opd2404_surface_fences(keys, n, issued, retired, &status)) {
        unsigned reason=status&0xff;
        busy=reason==3;
        if (reason==4 || reason==9 || reason==10) padDpuPerf.lastAliases=status>>8;
        padDpuCount(padDpuPerf.refused[reason<11 ? reason : 0]);
        return false;
    }
    padDpuCount(padDpuPerf.precise);
    if (int32_t(*issued-*retired)>0) padDpuCount(padDpuPerf.pendingExact);
    if (status & 0x100u) padDpuCount(padDpuPerf.unrelated);
    if ((status&0xff) == 2) padDpuCount(padDpuPerf.skipped);
    return true;
}

int padQuerySwapFences(const OriginalLegacySwapRequest *request, uint32_t *issued, uint32_t *retired) {
    // The family gate keeps the previous latch and this queue head stable
    // across retries. Only sample the panel when starting a new fence wait.
    if (!fenceSince) {
        padMeasuredSwap = padHaveDirectCounter && padUseSlots && !padBlanked ? request : nullptr;
        padSawReadyFence = false;
        if (padMeasuredSwap && padDisplayBusLive()) {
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
            const bool crossed = (!padBlanked && padDisplayBusLive()) &&
                                 (padRead(0x360ac) != padVblank.readyFrame[0] ||
                                  padRead(0x370ac) != padVblank.readyFrame[1]);
            if (padInFenceAction) __atomic_fetch_add(&opd2404_fence_dispatch[0], 1, __ATOMIC_RELAXED);
            __atomic_fetch_add(&opd2404_fence_dispatch[1], ns / 1000, __ATOMIC_RELAXED);
            if (crossed) __atomic_fetch_add(&opd2404_fence_dispatch[2], 1, __ATOMIC_RELAXED);
            __atomic_add_fetch(&opd2404_gpu_fence_snapshots, 1u, __ATOMIC_RELAXED);
            padVblank.snapshotReady = false;
        }
        IOSimpleLockUnlockEnableInterrupt(padVblank.lock, state);
        if (ready) {
            if (!fenceCaptured && padDeferredFence==request) {
                padDeferredFence=nullptr;
                // Before the first successful query a completion wakeup
                // reports the entire queue. If it still has work, resolve
                // the producer on the unchanged head before adopting that
                // queue tail. The original snapshot remains a safe fallback.
                if (int32_t(*issued-*retired)<=0) {
                    padDpuCount(padDpuPerf.idleWake);
                    return 1;
                }
                uint32_t target=0,done=0;
                bool busy=false;
                if (padProducerFences(request,&target,&done,busy)) {
                    padDpuCount(padDpuPerf.resolvedWake);
                    if (int32_t(*issued-target)>0) padDpuCount(padDpuPerf.shortWake);
                    *issued=target;
                    *retired=done;
                    return 1;
                }
                padDpuCount(padDpuPerf.global);
                padDpuCount(padDpuPerf.pendingGlobal);
                padDpuCount(padDpuPerf.globalWake);
            }
            return 1;
        }
    }
    if (!fenceCaptured) {
        const bool retry=padDeferredFence==request;
        bool busy=false;
        if (padProducerFences(request,issued,retired,busy)) {
            if (retry) padDpuCount(padDpuPerf.resolvedTimer);
            padDeferredFence=nullptr;
            return 1;
        }
        // Both queries acquire g.lock. Do not issue a second try-lock
        // for the whole queue after the scoped query lost the same race.
        if (busy) {
            if (!retry) padDpuCount(padDpuPerf.deferred);
            padDeferredFence=request;
            return 0;
        }
        padDeferredFence=nullptr;
        padDpuCount(padDpuPerf.global);
        const int ready=opd2404_frame_fences(issued,retired);
        if (ready!=1) padDpuCount(padDpuPerf.noSnapshot);
        else if (int32_t(*issued-*retired)>0) padDpuCount(padDpuPerf.pendingGlobal);
        return ready;
    }
    return opd2404_frame_fences(issued, retired);
}

void padMarkReadyFence(const OriginalLegacySwapRequest *request) {
    if (padMeasuredSwap != request) return;
    padSawReadyFence = true;
    if (!padBlanked && padDisplayBusLive() && padMissStage == CleaningToProgram &&
        (padRead(0x360ac) != padLastCounter[0] || padRead(0x370ac) != padLastCounter[1]))
        padMissStage = WaitingForFence;
}

void padForgetSwapFence(const OriginalLegacySwapRequest *request) {
    if (padReservedFor==request) padReleaseReservations();
    if (padDeferredFence==request) padDeferredFence=nullptr;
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
    return opd2404_dpu_bus_live_fast() && opd2404_dpu_bus_live();
}
uint32_t padRead(unsigned offset) const {
    if (!padDpu || !opd2404_dpu_bus_live_fast()) {
        __atomic_fetch_add(&padDpuDiag.collapsedMmioBlocked, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&padDpuDiag.collapsedMmioLastOff, offset, __ATOMIC_RELAXED);
        return 0u;
    }
    return padDpu[offset / 4];
}
void padWrite(unsigned offset, uint32_t value) {
    if (!padDpu || !opd2404_dpu_bus_live_fast()) {
        __atomic_fetch_add(&padDpuDiag.collapsedMmioBlocked, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&padDpuDiag.collapsedMmioLastOff, offset | 0x80000000u, __ATOMIC_RELAXED);
        return;
    }
    padDpu[offset / 4] = value;
    ++padRegWrites;
}
void padConfigureUbwc() {
    // MDSS global registers live at offset zero, before MDP_TOP. Only
    // change the global format while the qualified linear GOP owns CTL0.
    // Bank XOR depends on stride and is invisible on the native UI pitch.
    constexpr unsigned reg[] = {0x144,0x150,0x154};
    constexpr uint32_t target[] = {padUbwcStatic,3u,1u}; // SDE UBWC 4.3
    padUbwcDiag.decoder=padRead(0x58);
    bool match=true;
    for (unsigned i=0;i<3;++i) {
        padUbwcDiag.boot[i]=padRead(reg[i]);
        match &= padUbwcDiag.boot[i]==target[i];
    }
    if (padUbwcDiag.decoder!=padUbwcVersion) {
        ++padUbwcDiag.rejected;
        return;
    }
    if (match) {
        __atomic_store_n(&padUbwcDiag.ready,1u,__ATOMIC_RELEASE);
        return;
    }
    if (padRead(0x170f4) || padRead(0x160ec) || padRead(0x170ec)) {
        ++padUbwcDiag.rejected;
        return;
    }
    for (unsigned i=0;i<3;++i) padWrite(reg[i],target[i]);
    __asm__ volatile("dsb sy" ::: "memory");
    for (unsigned i=0;i<3;++i) {
        if (padRead(reg[i])==target[i]) continue;
        for (unsigned n=0;n<3;++n) padWrite(reg[n],padUbwcDiag.boot[n]);
        __asm__ volatile("dsb sy" ::: "memory");
        ++padUbwcDiag.rejected;
        return;
    }
    ++padUbwcDiag.configured;
    __atomic_store_n(&padUbwcDiag.ready,1u,__ATOMIC_RELEASE);
}
static bool padAnyUnderrun() {
    return (__atomic_load_n(&padIrqDiag.underrun[1], __ATOMIC_RELAXED) |
            __atomic_load_n(&padIrqDiag.underrun[2], __ATOMIC_RELAXED)) != 0u;
}
void padUpdateDpuPerf(bool cwb) const {
    if (padBlanked || padDcsAsleep || !padReady) return;
    unsigned layers = 0u;
    bool scaled = false;
    for (unsigned l = 0u; l < kPadLayers; ++l) {
        if (!padCurActive[l]) continue;
        ++layers;
        if (padGeomScaled(padCurGeom[l])) scaled = true;
    }
    const bool dpActive = (opd2404_dpu_power_refmask() & OPD2404_DPU_CLIENT_DP) != 0u;
    opd2404_dpu_update_perf(padActivePanelHz ? padActivePanelHz : 120u,
                            layers ? layers : 1u, scaled, cwb, dpActive, padAnyUnderrun());
}
bool padEnsureDsiMaps() {
    static constexpr uint32_t kDsiAddr[2] = {0x0ae94000u, 0x0ae96000u};
    for (unsigned i = 0; i < 2u; ++i) {
        if (!padDsiHost[i]) {
            padDsiHostMap[i] = padMapWindow(kDsiAddr[i], 0x1000u, kIOMapInhibitCache);
            if (!padDsiHostMap[i]) return false;
            padDsiHost[i] = reinterpret_cast<volatile uint32_t *>(padDsiHostMap[i]->getVirtualAddress());
        }
    }
    return true;
}
bool padQualify() {
    if (padTried) return padQualified;
    if (!primary || !bootMapping || bootMapping->getPhysicalAddress() != padBase ||
        bootMapping->getLength() < 12000 * padHeight) return false;
    opd2404_flip_stats[0] = 1;
    bool needCold = !padDisplayBusLive();
    if (!needCold) {
        padDpuMap = padMapWindow(0x0ae00000, 0x84000, kIOMapInhibitCache);
        if (!padDpuMap) return false;
        padDpu = reinterpret_cast<volatile uint32_t *>(padDpuMap->getVirtualAddress());
        needCold = (padRead(0x36000) != 1u || padRead(0x160f4) != 6u);
    }
    if (needCold) {
        padFormat = 0x237ffu;
        padPattern = 0x03020001u;
        padVig1OutXy = 750u;
        padActivePanelHz = 120u;
        if (!padColdBringup(true)) return false;
        __atomic_store_n(&opd2404_panel_mode[1], 120u, __ATOMIC_RELEASE);
        __atomic_store_n(&opd2404_panel_active_hz, 120, __ATOMIC_RELEASE);
        for (unsigned t = 0; t < 40u && padRead(0x16018); ++t) IOSleep(1);
    }
    padTried = true;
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
        padFetchCfgSaved[i] = padRead(p + 0x48);
    }
    padConfigureUbwc();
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
// Restore the exact firmware fetch trigger on handoff failure.
static constexpr unsigned padHTotal = 738, padSlowLines = 4712, padFastLines = 2356;

void padSetPeriods(volatile uint32_t *host[2], unsigned lines) {
    for (unsigned i = 0; i < 2; ++i) {
        host[i][0x1e8 / 4] = 1;  // Double-buffer the host timing.
        __asm__ volatile("dsb sy" ::: "memory");
        host[i][0x2c / 4] = ((lines - 1) << 16) | (padHTotal - 1);
        host[i][0x1e4 / 4] = 1;
        padWrite(0x36170 + 0x1000 * i, lines==padSlowLines ? 1720279u : padTiming(120)->fetchStart());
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
#include "PadDpuPanel.inc"
#include "PadDpuDsc.inc"
#include "PadDpuColor.inc"
#include "PadDpuWriteback.inc"
static void padAutoWakeFired(OSObject *owner, IOInterruptEventSource *, int) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    const int mode = __atomic_load_n(&opd2404_panel_auto_hz, __ATOMIC_ACQUIRE);
    if (!mode || self->padBlanked) return;
    const unsigned maxHz = (mode >= 2) ? 144u : 120u;
    if (self->padActivePanelHz < maxHz) {
        const IOReturn rc = self->padSwitchPanelHzAsync(maxHz, 1u);
        if (rc == kIOReturnBusy && self->padAutoHzTimer) self->padAutoHzTimer->setTimeoutMS(16);
        else if (self->padAutoHzTimer) self->padAutoHzTimer->setTimeoutMS(500);
    } else if (self->padAutoHzTimer) {
        self->padAutoHzTimer->setTimeoutMS(500);
    }
}
void padAutoHzObserveSwap(uint64_t nowAbs) {
    const int mode = __atomic_load_n(&opd2404_panel_auto_hz, __ATOMIC_ACQUIRE);
    if (!mode || padBlanked) return;
    const unsigned maxHz = (mode >= 2) ? 144u : 120u;
    uint64_t nowNs = 0;
    absolutetime_to_nanoseconds(nowAbs, &nowNs);
    const uint64_t dtNs = (padAutoLastSwapNs && nowNs > padAutoLastSwapNs) ? (nowNs - padAutoLastSwapNs) : 0ULL;
    padAutoLastSwapNs = nowNs;
    if (dtNs >= 4000000ULL && dtNs <= 100000000ULL) {
        padAutoDtRing[padAutoDtHead] = dtNs;
        padAutoDtHead = (padAutoDtHead + 1u) % 12u;
        if (padAutoDtCount < 12u) ++padAutoDtCount;
    } else if (dtNs > 250000000ULL) {
        padAutoDtCount = 0u;
    }
    const unsigned curHz = padActivePanelHz ? padActivePanelHz : 120u;
    const uint64_t lastInputAbs = __atomic_load_n(&padVblank.lastInputAbs, __ATOMIC_ACQUIRE);
    uint64_t inputAgeNs = UINT64_MAX;
    if (lastInputAbs && nowAbs >= lastInputAbs)
        absolutetime_to_nanoseconds(nowAbs - lastInputAbs, &inputAgeNs);
    const bool recentInput = (inputAgeNs < 450000000ULL);
    bool hasVideoPlane = false;
    for (unsigned l = 0; l < kPadLayers; ++l) {
        if (padCurVideo[l].enabled()) { hasVideoPlane = true; break; }
    }
    // Real-Mac ProMotion policy:
    // 1. Any touch/keyboard/trackpad/GPU input wakes immediately to maxHz (120 Hz) on Frame 0.
    // 2. When input has been quiet >= 600 ms and we have >= 10 steady frames of video cadence,
    //    lock cleanly to exact integer multiples (24->48, 25->50, 30/60->60 Hz).
    // 3. Any interactive swap while below maxHz (and not locked in steady video cadence) wakes
    //    immediately to maxHz on Frame 0 — zero 30 Hz lock-in trap!
    unsigned videoTarget = 0u;
    if (!recentInput && inputAgeNs >= 600000000ULL && padAutoDtCount >= 10u) {
        const uint32_t gpuBusy = &opd2404_gpu_busy_pct
            ? __atomic_load_n(&opd2404_gpu_busy_pct, __ATOMIC_RELAXED) : 0u;
        if (hasVideoPlane || gpuBusy < 35u) {
            uint64_t sorted[12];
            const unsigned n = padAutoDtCount;
            for (unsigned i = 0; i < n; ++i) sorted[i] = padAutoDtRing[i];
            for (unsigned i = 1; i < n; ++i) {
                const uint64_t k = sorted[i];
                unsigned j = i;
                while (j > 0 && sorted[j - 1] > k) { sorted[j] = sorted[j - 1]; --j; }
                sorted[j] = k;
            }
            const uint64_t med = sorted[n / 2u];
            unsigned inBand = 0u;
            for (unsigned i = 0; i < n; ++i) {
                const uint64_t diff = sorted[i] > med ? (sorted[i] - med) : (med - sorted[i]);
                if (diff <= 2500000ULL) ++inBand;
            }
            if (inBand >= n - 2u) {
                if (med >= 40200000ULL && med <= 43000000ULL) videoTarget = 48u;
                else if (med >= 38500000ULL && med < 40200000ULL) videoTarget = 50u;
                else if ((med >= 31500000ULL && med <= 35500000ULL) ||
                         (med >= 15500000ULL && med <= 17800000ULL)) videoTarget = 60u;
            }
        }
    }
    if (videoTarget && !recentInput) {
        if (curHz != videoTarget) (void)padSwitchPanelHzAsync(videoTarget, 3u);
    } else if (curHz < maxHz) {
        (void)padSwitchPanelHzAsync(maxHz, 1u);
    }
    if (padAutoHzTimer) {
        const int minHz = __atomic_load_n(&opd2404_panel_auto_min_hz, __ATOMIC_RELAXED);
        if (padActivePanelHz > unsigned(minHz > 30 ? minHz : 30))
            padAutoHzTimer->setTimeoutMS(padActivePanelHz > 60u ? 450 : 1800);
    }
}
static void padAutoHzIdleFired(OSObject *owner, IOTimerEventSource *) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    const int mode = __atomic_load_n(&opd2404_panel_auto_hz, __ATOMIC_ACQUIRE);
    if (!mode || self->padBlanked) return;
    const uint64_t nowAbs = mach_absolute_time();
    self->padAccountHzResidency(nowAbs);
    self->padVerifyAsyncHz();
    const unsigned maxHz = (mode >= 2) ? 144u : 120u;
    const uint64_t lastInputAbs = __atomic_load_n(&padVblank.lastInputAbs, __ATOMIC_ACQUIRE);
    uint64_t inputIdleNs = 3000000000ULL;
    if (lastInputAbs && nowAbs >= lastInputAbs)
        absolutetime_to_nanoseconds(nowAbs - lastInputAbs, &inputIdleNs);
    if (inputIdleNs < 400000000ULL) {
        if (self->padActivePanelHz < maxHz) {
            const IOReturn rc = self->padSwitchPanelHzAsync(maxHz, 1u);
            if (rc == kIOReturnBusy && self->padAutoHzTimer) self->padAutoHzTimer->setTimeoutMS(16);
            else if (self->padAutoHzTimer) self->padAutoHzTimer->setTimeoutMS(450);
        } else if (self->padAutoHzTimer) {
            self->padAutoHzTimer->setTimeoutMS(450);
        }
        return;
    }
    if (self->padPending) {
        if (self->padAutoHzTimer) self->padAutoHzTimer->setTimeoutMS(100);
        return;
    }
    const int minCfg = __atomic_load_n(&opd2404_panel_auto_min_hz, __ATOMIC_RELAXED);
    const unsigned minHz = (minCfg == 60) ? 60u : 30u;
    if (self->padActivePanelHz <= minHz) return;
    uint64_t nowNs = 0;
    absolutetime_to_nanoseconds(nowAbs, &nowNs);
    const uint64_t swapIdleNs = self->padAutoLastSwapNs && nowNs >= self->padAutoLastSwapNs
        ? (nowNs - self->padAutoLastSwapNs) : 3000000000ULL;
    const uint64_t idleNs = swapIdleNs < inputIdleNs ? swapIdleNs : inputIdleNs;
    const unsigned target = (self->padActivePanelHz > 60u) ? (idleNs >= 400000000ULL ? 60u : 0u)
                                                           : (idleNs >= 2000000000ULL ? minHz : 0u);
    if (target && target != self->padActivePanelHz) {
        const IOReturn rc = self->padSwitchPanelHzAsync(target, 2u);
        if (rc == kIOReturnBusy && self->padAutoHzTimer) self->padAutoHzTimer->setTimeoutMS(50);
        else if (rc == kIOReturnSuccess && target > minHz && self->padAutoHzTimer)
            self->padAutoHzTimer->setTimeoutMS(1800);
    } else if (self->padAutoHzTimer) {
        self->padAutoHzTimer->setTimeoutMS(400);
    }
}
bool padColdBringup(bool pulseReset) {
    if (__atomic_load_n(&opd2404_panel_auto_hz, __ATOMIC_ACQUIRE) == 1 && padActivePanelHz < 120u) {
        padActivePanelHz = 120u;
        __atomic_store_n(&opd2404_panel_active_hz, 120, __ATOMIC_RELEASE);
    }
    const auto *mode = padTiming(padActivePanelHz ? padActivePanelHz : 120u);
    if (!mode) return false;
    auto failCold = [&](uint32_t code) -> bool {
        padPanelDiag.failure = code;
        IOLog("OPD2404 DPU: padColdBringup failed code=%u hz=%u pkt=%#x\n",
              code, mode->hz, padPanelDiag.failedPacket);
        if (native_ufs_dpu_step) {
            native_ufs_dpu_step(80u + code, mode->hz, padDpu && padDisplayBusLive() ? padRead(0x360acu) : 0u,
                                padPanelDiag.failedRate, padDpu && padDisplayBusLive() ? padRead(0x16018u) : 0u,
                                padPanelDiag.intStatus[0], padPanelDiag.failedPacket);
        }
        return false;
    };
    auto markCold = [&](uint32_t step) {
        if (native_ufs_dpu_step) {
            native_ufs_dpu_step(step, mode->hz, padDeepAsleep ? 1u : 0u,
                                padDsiAsleep ? 1u : 0u, opd2404_dpu_power_refmask(), 0u, 0u);
        }
    };
    const bool dpActive = (opd2404_dpu_power_refmask() & OPD2404_DPU_CLIENT_DP) != 0u;
    const bool wasDown = !opd2404_dpu_bus_live();
    markCold(71u);
    if (!opd2404_dpu_power_ref(OPD2404_DPU_CLIENT_INTERNAL, true)) return failCold(10u);
    if (!padDpuMap) {
        padDpuMap = padMapWindow(0x0ae00000u, 0x84000u, kIOMapInhibitCache);
        if (!padDpuMap) return failCold(10u);
        padDpu = reinterpret_cast<volatile uint32_t *>(padDpuMap->getVirtualAddress());
    }
    markCold(72u);
    if (&native_ufs_dpu_smmu_rearm) (void)native_ufs_dpu_smmu_rearm();
    if (wasDown) (void)opd2404_dpu_vbif_init();
    opd2404_dpu_invalidate_qos_cache();
    if (!opd2404_dpu_dsi_power_on(false)) return failCold(11u);
    IOSleep(1);
    if (!padEnsureDsiMaps()) return failCold(11u);
    if (!padEnsureDscCold()) return failCold(11u);
    markCold(73u);
    // Send all LP11 panel reset & DCS/PPS init BEFORE starting CTL0 or enabling video mode:
    // triggering CTL_START/CTL_PERIPH_FLUSH while DSI_CTRL is in command-only mode (0x1f5)
    // latches CMD_MODE_MDP_BUSY (0x5) and blocks subsequent DMA SW triggers (0x8007).
    if (!padResetMap) padResetMap = padMapWindow(0x0f185000u, 0x1000u, kIOMapInhibitCache);
    if (pulseReset) (void)padPulsePanelReset();
    if (!padSendDcs(padDcsOn)) return failCold(12u);
    if (padDsc && padDsc->verified && !padDscSendPps()) return failCold(13u);
    if (!padSameDcs(mode->select, padPanelModes[0].select) && !padSendDcs(mode->select)) return failCold(14u);
    if (padCabcMode && padSetCabc(padCabcMode) != kIOReturnSuccess) return failCold(14u);
    markCold(74u);
    // Program exact target-Hz DSI0/1 timings directly (DSI_TIMING_DB_MODE=0) BEFORE
    // enabling video mode so non-120 Hz wakes (e.g. 144 Hz) never start Frame 0 with
    // mismatched 120 Hz gDsiSnap active timings vs 144 Hz INTF1/2 timings.
    padApplyDsiTimingDirect(*mode);
    opd2404_dpu_dsi_set_video(true);
    const uint32_t savedIntrEn = dpActive ? (padRead(0x1010u) & (padExtVblank | padIntfUnderrun[0])) : 0u;
    const pad_dpu::bringup::Timing tm{
        mode->hpw, mode->hbp, mode->hfp, mode->vpw, mode->vbp, mode->vfp, padWidth, padHeight
    };
    const uint32_t fmt = padFormat ? padFormat : 0x237ffu;
    const uint32_t pat = padPattern ? padPattern : 0x03020001u;
    const uint32_t fetchCfg = padFetchCfgSaved[0] ? padFetchCfgSaved[0] : 0x87u;
    // Program VIG0..3 FDT QoS/CDP before CTL_START/INTF_EN to avoid frame-0 underruns.
    for (unsigned i = 0; i < 4u; ++i)
        opd2404_dpu_setup_pipe_qos(i, false, false, true, true);
    pad_dpu::bringup::programCore(
        [this](uint32_t off, uint32_t v) { padWrite(off, v); },
        padDsc->lane, tm, padBase, padUbwcStatic, fmt, pat, fetchCfg);
    if (savedIntrEn) padWrite(0x1010u, savedIntrEn);
    __asm__ volatile("dsb sy" ::: "memory");
    padWrite(0x3608cu, 0x11u);
    padWrite(0x3708cu, 0x11u);
    padWrite(0x360a8u, 3u);
    padWrite(0x370a8u, 3u);
    // Start master INTF1 first (sde_encoder_phys_vid.c:1261); mirror to INTF2 only if needed.
    padWrite(0x36000u, 1u);
    __asm__ volatile("dsb sy" ::: "memory");
    if (!(padRead(0x37000u) & 1u)) padWrite(0x37000u, 1u);
    __asm__ volatile("dsb sy" ::: "memory");
    markCold(75u);
    if (!padConfirmPeriods(*mode)) return failCold(15u);
    padPanelDiag.failure = 0;
    padDmaInited = false;
    padInitDmaPipes();
    padSuspendIrqs(false);
    if (padVblankSource && padVblank.lock) {
        const auto st = IOSimpleLockLockDisableInterrupt(padVblank.lock);
        padVblank.regs = padDpu;
        padVblank.registerMap = padDpuMap;
        padSetUnderrunIrqLocked(padIntfUnderrun[1] | padIntfUnderrun[2], true);
        IOSimpleLockUnlockEnableInterrupt(padVblank.lock, st);
    }
    padDma45Inited = false;
    padDmaWasActive = false;
    padVigWasUbwc = false;
    padDmaWasUbwc = false;
    padVigWasExtFmt = false;
    padPipeCpMask = 0u;
    padPipeFlipMask = 0u;
    padUsedPipeMask = 0xfu;
    padUsedMrMask = 0u;
    padLayoutLatched = false;
    padLayoutQueued = false;
    padCustomMode = false;
    padDeepAsleep = false;
    padDsiAsleep = false;
    padDcsAsleep = false;
    ++padPanelDiag.reinit;
    padApplyBorderAndDim(padCurBg, padDimArgb, true);
    if (padDimArgb || (padCurBg & 0x00ffffffu)) padWrite(0x16018u, 0x3c0u);
    (void)padRestoreColor();
    padPeriodEst = {};
    padLastHwVblankAbs = 0;
    return true;
}
IOReturn padColdReset() {
    if (!padReady || !padQualified || padBlanked || padDcsAsleep || padChangingMode)
        return kIOReturnNotReady;
    padWaitForCapture();
    if (padWbArmed || padWbBusy) return kIOReturnBusy;
    if (padPending) {
        const uint64_t end = nowUs() + 2u * 1000000u / (padActivePanelHz ? padActivePanelHz : 120u) + 5000u;
        while (padPending && (padRead(0x360ac) == padFrame[0] || padRead(0x370ac) == padFrame[1]) && nowUs() < end)
            IOSleep(1);
        padLatch();
    }
#if PAD_BACKLIGHT_PM
    (void)opd2404_backlight_power(false);
#endif
    if (!padBlankForSleep()) {
#if PAD_BACKLIGHT_PM
        (void)opd2404_backlight_power(true);
#endif
        return kIOReturnBusy;
    }
    const bool slept = padPanelStandby(true);
    if (!slept) {
        if (padDpu && padDisplayBusLive()) {
            padWrite(0x36000u, 0u);
            padWrite(0x37000u, 0u);
            __asm__ volatile("dsb sy" ::: "memory");
            IOSleep(2);
            opd2404_dpu_dsi_power_off();
        }
        padDsiAsleep = true;
    }
    IOSleep(100);
    const bool woke = slept ? padPanelStandby(false) : padColdBringup(true);
    padBlanked = !woke;
#if PAD_BACKLIGHT_PM
    if (woke) (void)opd2404_backlight_power(true);
#endif
    if (woke) {
        padArmVblank();
        kickSwapQueue();
    }
    return woke ? kIOReturnSuccess : kIOReturnIOError;
}
static IOReturn padHzAction(OSObject *owner, void *arg0, void *operation, void *target, void *) {
    auto *self = static_cast<NativeLegacyDisplay *>(owner);
    const unsigned reqHz = static_cast<unsigned>(uintptr_t(arg0));
    if (uintptr_t(operation)==PadColdReset) return self->padColdReset();
    if (uintptr_t(operation)==PadSetHsic) return self->padSetHsic(reqHz);
    if (uintptr_t(operation)==PadSetDither) return self->padSetDither(reqHz);
    if (uintptr_t(operation)==PadSetIgc) return self->padSetIgc(reqHz);
    if (uintptr_t(operation)==PadSetGamut) return self->padSetGamut(reqHz);
    if (uintptr_t(operation)==PadReleaseDma45) return self->padReleaseDma45();
    if (uintptr_t(operation)==PadSetDim) return self->padSetDim(reqHz);
    if (uintptr_t(operation)==PadEndCapture) {
        self->padWbClosing=true;
        self->padWaitForCapture();
        return kIOReturnSuccess;
    }
    if (uintptr_t(operation)==PadCapture) return self->padWbCapture(reqHz,static_cast<PadWbTarget *>(target));
    if (uintptr_t(operation)==PadSetCabc) {
        if (self->padDcsAsleep || self->padChangingMode || self->padBlanked) return kIOReturnNotReady;
        return self->padSetCabc(reqHz);
    }
    if (reqHz == 0u) {
        const int aMode = (self->padActivePanelHz == 144u) ? 2 : 1;
        __atomic_store_n(&opd2404_panel_auto_hz, aMode, __ATOMIC_RELEASE);
        if (self->padActivePanelHz != (aMode >= 2 ? 144u : 120u)) {
            IOReturn status = self->padSwitchPanelHz(aMode >= 2 ? 144u : 120u);
            if (status != kIOReturnSuccess) return status;
        } else {
            native_legacy_set_refresh_properties(self);
        }
        if (self->padAutoHzTimer)
            self->padAutoHzTimer->setTimeoutMS(500);
        return kIOReturnSuccess;
    }
    __atomic_store_n(&opd2404_panel_auto_hz, 0, __ATOMIC_RELEASE);
    const auto rc = self->padSwitchPanelHz(reqHz);
    if (rc != kIOReturnSuccess) return rc;
    return kIOReturnSuccess;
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
        &native_ufs_dpu_map && &native_ufs_dpu_state && (native_ufs_dpu_state >> 31)) {
        directPages = static_cast<uint64_t *>(IOMallocData(16384 * sizeof(uint64_t)));
        padUseSlots = directPages != nullptr;
    }
    padReady = true;
    opd2404_dpu_rm_register_release(&padRmReleaseDpCb);
    (void)opd2404_dpu_power_init();
    (void)opd2404_dpu_power_ref(OPD2404_DPU_CLIENT_INTERNAL, true);
    opd2404_dpu_dsi_capture_boot();
    (void)opd2404_dpu_vbif_init();
    for (unsigned i = 0; i < 4u; ++i)
        opd2404_dpu_setup_pipe_qos(i, false, false, true, true);
    unsigned cpuPresent = 0;
    padCommitDirect = PAD_DPU_COMMIT_ACTIVE &&
                      PE_parse_boot_argn("offline-legacy-cpu-present", &cpuPresent, sizeof(cpuPresent)) &&
                      cpuPresent == 1;
    padInitVblank(loop);
    padReadDscHandoff();
    padInitPanelMonitor(loop);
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
    padWaitForCapture();
    if (!padInitialize()) return false;
    if (padBlanked) return true;
    if (padWbArmed && (!padDisplayBusLive() || !padWbDrain())) return false;
    // Cancel all asynchronous display timers and GPU fence waiters BEFORE blanking
    // and collapsing MDSS_CORE_GDSC so no deferred callback can touch DPU MMIO
    // after power-down (which hangs the SM8650 NoC and triggers PS_HOLD reset).
    if (padAutoHzTimer) padAutoHzTimer->cancelTimeout();
    padCancelTimedPresent();
    if (fenceFor) padForgetSwapFence(fenceFor);
    else padEndGpuWait();
    padMeasuredSwap = nullptr;
    if (padTimer) padTimer->cancelTimeout();
    // Both targets remain owned by this display. A previously scheduled latch
    // can still occur while macOS finishes the sleep transition.
    for (unsigned i = 0; i < padChunks; ++i)
        bzero(reinterpret_cast<void *>(padChunkBase[i]), padBacking[i]->getLength());
    auto *boot = reinterpret_cast<uint8_t *>(bootMapping->getVirtualAddress());
    if (!native_legacy_fill_pixels(boot, 12000 * padHeight, 12000, padWidth, padHeight, 0xff000000u))
        return false;
    __asm__ volatile("dsb sy" ::: "memory");
    const OriginalLegacySwapRequest *pendingReq = padPending;
    if (pendingReq || shownSlot >= 0 || pendingSlot >= 0 || padShownSlot1 >= 0 || padPendingSlot1 >= 0 || padCustomMode) {
        // A power request can arrive between a direct submit and its latch.
        // The replacement is the cleared firmware frame. Keep all surface
        // references until the pipes have latched the replacement.
        padProgram(false);
        if (!padWaitBootLatch()) return false;
        padPending = nullptr;
        padCanceled = false;
        padRecoveryStage = 0;
        padWatchLatch(true);
        pendingSlot = shownSlot = -1;
        padPendingSlot1 = padShownSlot1 = -1;
        padDropExtraLayers();
        padNextTail = padTailShown = false;
        padCurActive[0] = padCurActive[1] = false;
        padNextActive[0] = padNextActive[1] = false;
        padCurFormat[0] = padCurFormat[1] = padNextFormat[0] = padNextFormat[1] = 0u;
        padCurTransfer[0] = padCurTransfer[1] = padNextTransfer[0] = padNextTransfer[1] = 0u;
        padSyncValidatedState();
        OSSafeReleaseNULL(padShownView);
        OSSafeReleaseNULL(padNextView);
        OSSafeReleaseNULL(padShownView1);
        OSSafeReleaseNULL(padNextView1);
        opd2404_scanout_latched(nullptr, 0, 0);
    }
    padBlanked = true;
    __atomic_store_n(&opd2404_dpu_stuck_since_cnt, 0ULL, __ATOMIC_RELEASE);
    padArmVblank();
    if (pendingReq) {
        native_legacy_transfer_observed(kIOReturnSuccess, pendingReq, 0);
        finishTransfer(pendingReq, true);
    }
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
        // LM stages 4..10 (CTL stages 6..12, +0x80..+0x110): premultiplied BGRA alpha-over.
        // const_alpha: fg=0xff (bits 23:16), bg=0x00 (bits 7:0).
        // blend_op: FG_ALPHA_FG_CONST(0<<0) | BG_ALPHA_FG_PIXEL(2<<8) | BG_INV_ALPHA(1<<10) = 0x600.
        for (unsigned st = 4u; st < 11u; ++st) {
            const unsigned bo = lm + 0x20u + st * 0x18u;
            padWrite(bo + 0x04u, 0x00ff0000u);
            padWrite(bo + 0x00u, 0x00000600u);
        }
        opd2404_dpu_setup_pipe_qos(4u + i, false, false, true, true);
    }
    padDmaInited = true;
}
void padInitDma45() {
    if (padDma45Inited || opd2404_dpu_rm_dp_active()) return;
    const unsigned vig0 = padPipe(0);
    const uint32_t fetchCfg = padRead(vig0 + 0x48);
    const uint32_t clkCtrl = padRead(vig0 + 0x330);
    for (unsigned i = 4u; i < 6u; ++i) {
        const unsigned d = padDma(i);
        padWrite(d + 0x28, 0u);
        padWrite(d + 0x3c, 0u);
        padWrite(d + 0x40, 0u);
        padWrite(d + 0x44, 0u);
        padWrite(d + 0x48, fetchCfg);
        padWrite(d + 0xb4, 0u);
        padWrite(d + 0x170, 0u);
        padWrite(d + 0x330, clkCtrl);
        opd2404_dpu_setup_pipe_qos(4u + i, false, false, true, true);
    }
    padDma45Inited = true;
}
bool padApplyBorderAndDim(uint32_t bgArgb, uint32_t dimArgb, bool force) {
    bool wrote = false;
    if (force || bgArgb != padAppliedBg) {
        uint32_t c0 = 0u, c1 = 0u;
        pad_dpu::rm::packBorderColor(bgArgb, c0, c1);
        for (unsigned i = 0; i < 4u; ++i) {
            const unsigned lm = padLm(i);
            padWrite(lm + 0x08u, c0);
            padWrite(lm + 0x10u, c1);
        }
        padAppliedBg = bgArgb;
        padDpuPerf.bgArgb = bgArgb;
        wrote = true;
    }
    if (force || dimArgb != padDpuPerf.dimArgb) {
        uint32_t c0 = 0u, c1 = 0u, alpha = 0u;
        pad_dpu::rm::packDimColor(dimArgb, c0, c1, alpha);
        const uint32_t sz = (padHeight << 16) | 750u;
        for (unsigned i = 0; i < 4u; ++i) {
            // Stage 8 (CTL stage 10, LM_BLEND8 @ +0xe0): reserved above 4 active SSPP layers (5..8).
            const unsigned bo = padLm(i) + 0x20u + 8u * 0x18u;
            if (alpha) {
                padWrite(bo + 0x08u, c0);
                padWrite(bo + 0x0cu, c1);
                padWrite(bo + 0x10u, sz);
                padWrite(bo + 0x14u, 0u);
                padWrite(bo + 0x00u, 1u << 16); // enable FG color fill, const FG/BG alpha
                padWrite(bo + 0x04u, (alpha << 16) | (0xffu - alpha));
            } else {
                padWrite(bo + 0x00u, 0x00000600u);
                padWrite(bo + 0x04u, 0x00ff0000u);
            }
        }
        padDpuPerf.dimArgb = dimArgb;
        wrote = true;
    }
    return wrote;
}
IOReturn padSetDim(uint32_t argb) {
    if (!padDpu || !padQualified || !padDisplayBusLive()) return kIOReturnNotReady;
    padDimArgb = argb;
    if (padApplyBorderAndDim(padCurBg, padDimArgb, true)) {
        __asm__ volatile("dsb sy" ::: "memory");
        padWrite(0x16018u, 0x3c0u);
        __asm__ volatile("dsb sy" ::: "memory");
    }
    return kIOReturnSuccess;
}
IOReturn padReleaseDma45() {
    padDma45Inited = false;
    padLayoutLatched = padLayoutQueued = false;
    if (!(padUsedPipeMask & 0x300u) || !padDpu || !padDisplayBusLive()) {
        padUsedPipeMask &= ~0x300u;
        padUsedMrMask &= ~0x300u;
        padPipeCpMask &= ~0x300u;
        padPipeFlipMask &= ~0x300u;
        return kIOReturnSuccess;
    }
    for (unsigned i = 0; i < 4u; ++i) padWrite(0x160b8u + i * 4u, 0u);
    padWrite(0x160fcu, padRead(0x160fcu) & ~0x30u);
    const uint32_t mask = (1u << 13) | (1u << 14) | (1u << 17) | 0x3c0u;
    __asm__ volatile("dsb sy" ::: "memory");
    padWrite(0x16018u, mask);
    __asm__ volatile("dsb sy" ::: "memory");
    for (unsigned t = 0; t < 35u; ++t) {
        if (!(padRead(0x16018u) & ((1u << 13) | (1u << 14)))) break;
        IOSleep(1);
    }
    padUsedPipeMask &= ~0x300u;
    padUsedMrMask &= ~0x300u;
    padPipeCpMask &= ~0x300u;
    padPipeFlipMask &= ~0x300u;
    padCurPlan = {};
    padDpuCount(padDpuPerf.rmReleases);
    return kIOReturnSuccess;
}
uint32_t padPairX0(unsigned i) const {
    return (padVig1OutXy == 750u) ? ((i < 2u) ? 0u : 1500u) : (i * 750u);
}
unsigned padDirectCleanBytes(uint64_t physical, uint64_t viewLen, unsigned linearBytes) const {
    uint32_t totalBytes = 0;
    if (__atomic_load_n(&opd2404_dpu_ubwc_scanout, __ATOMIC_RELAXED) != 0 &&
        &opd2404_query_ubwc_surface &&
        opd2404_query_ubwc_surface(physical, &totalBytes, nullptr, nullptr, nullptr) &&
        totalBytes > linearBytes && uint64_t(totalBytes) <= viewLen) {
        return totalBytes;
    }
    return linearBytes;
}
PadUbwcScanInfo padQuerySlotUbwc(int slot, unsigned stride, const PadScanGeom &g) const {
    PadUbwcScanInfo info{};
    if (slot < 0 || slot >= int(kDirectSlots) || !opd2404_dpu_ubwc_ready()) return info;
    const PadUbwcScanInfo &su = padSlotUbwc[slot];
    const bool pitchOk = padSlotCompMem[slot] ? (stride <= su.pixelPitch) : (stride == su.pixelPitch);
    if (!su.active || !pitchOk ||
        !pad_dpu::ubwcCovers(su.totalBytes,su.pixelOffset,su.pixelPitch,su.flagPitch,
                             uint64_t(g.sx)+g.sw,uint64_t(g.sy)+g.sh))
        return info;
    return su;
}
void padClearPipeErrors(unsigned p, bool vig, unsigned idx) {
    // The status is sticky until W1C. Preserve evidence from every
    // programmed pipe, including faults between userspace samples.
    if (vig ? padVigWasUbwc : padDmaWasUbwc) {
        const uint32_t data=padRead(p+0x138), meta=padRead(p+0x12c);
        padDpuCount(padDpuPerf.ubwcSamples);
        if (data) { padDpuCount(padDpuPerf.ubwcDataErrors); padDpuPerf.ubwcLastData=data; }
        if (meta) { padDpuCount(padDpuPerf.ubwcMetaErrors); padDpuPerf.ubwcLastMeta=meta; }
        if (data || meta) padDpuPerf.ubwcErrorPipes |= 1u<<(idx+(vig ? 0 : 4));
        if (meta) padWrite(p+0x12c,1u<<31);
    }
    padWrite(p+0x138,1u<<31);
}
static uint8_t padReadTransfer(OSObject *surface, uint32_t fourcc) {
    if (!surface || fourcc == 0x42475241u || fourcc == 0x26424741u)
        return static_cast<uint8_t>(pad_dpu::Transfer::Sdr);
    uint8_t tr = (fourcc == 0x52476841u && halfOfferFormat() != NGP_RGBA16F_ENCODED)
        ? static_cast<uint8_t>(pad_dpu::Transfer::Linear)
        : static_cast<uint8_t>(pad_dpu::Transfer::Sdr);
    uint32_t seed = 0u;
    OSObject *attr = pad_surface_copy_value(surface, "TransferFunction", &seed);
    if (attr) {
        if (auto *s = OSDynamicCast(OSString, attr)) {
            if (s->isEqualTo("Linear")) tr = static_cast<uint8_t>(pad_dpu::Transfer::Linear);
            else if (s->isEqualTo("SMPTE_ST_2084_PQ")) tr = static_cast<uint8_t>(pad_dpu::Transfer::Pq);
            else if (s->isEqualTo("ITU_R_2100_HLG")) tr = static_cast<uint8_t>(pad_dpu::Transfer::Hlg);
            else if (s->isEqualTo("sRGB") || s->isEqualTo("ITU_R_709_2") || s->isEqualTo("ITU_R_2020"))
                tr = static_cast<uint8_t>(pad_dpu::Transfer::Sdr);
        }
        attr->release();
    }
    return tr;
}
void padProgramPipeSurface(unsigned p, bool isVig, unsigned idx, uint32_t addr, unsigned stride,
                           uint32_t bgraPat, const PadUbwcScanInfo &u, bool resetUbwc,
                           bool scaled=false, uint32_t fourcc=0u, uint8_t transfer=0u, uint8_t flip=0u) {
    const uint32_t flipBits = ((flip & 1u) ? (1u << 13) : 0u) | ((flip & 2u) ? (1u << 14) : 0u);
    const uint32_t baseOp = ((isVig && idx < 4u) ? padOpModeSaved[idx] : 0u) | (1u << 31) | flipBits;
    const uint32_t cpBit = 1u << (isVig ? idx : (4u + idx));
    if (u.active) {
        padWrite(p + 0x14, addr + u.pixelOffset);
        padWrite(p + 0x18, 0u);
        padWrite(p + 0x1c, addr);
        padWrite(p + 0x20, 0u);
        padWrite(p + 0x24, u.pixelPitch);
        padWrite(p + 0x28, u.flagPitch);
        padWrite(p + 0x30, padFormat | (2u << 30));
        padWrite(p + 0x34, 0x03010002u);
        padWrite(p + 0x38, baseOp | (1u << 0));
        if (flipBits) padPipeFlipMask |= cpBit;
        else padPipeFlipMask &= ~cpBit;
        const bool stats=isVig && scaled;
        if (stats) padWrite(p + 0x7c,0);
        padWrite(p + 0x44, 0x40000000u | (stats ? 1u<<24 : 0));
        padWrite(p + 0x48, padUbwcFetch);
        if (padPipeCpMask & cpBit) {
            padWrite(p + 0x200u, 0u);
            padWrite(p + 0x700u, 0u);
            padPipeCpMask &= ~cpBit;
        }
        padClearPipeErrors(p,isVig,idx);
    } else {
        pad_dpu::PixelFormat pf{padFormat, bgraPat, 4u, false, false, false};
        if (fourcc && fourcc != 0x42475241u && fourcc != 0x26424741u)
            (void)pad_dpu::decodePixelFormat(fourcc, 0u, padFormat, padPattern, pf);
        padWrite(p + 0x14, addr);
        padWrite(p + 0x24, stride);
        padWrite(p + 0x30, pf.srcFormat);
        padWrite(p + 0x34, pf.unpackPattern);
        if (resetUbwc || pf.is10Bit || pf.isFp16 || flipBits || (padPipeFlipMask & cpBit)) {
            padWrite(p + 0x18, 0u);
            padWrite(p + 0x1c, 0u);
            padWrite(p + 0x20, 0u);
            padWrite(p + 0x28, 0u);
            padWrite(p + 0x38, baseOp);
            if (flipBits) padPipeFlipMask |= cpBit;
            else padPipeFlipMask &= ~cpBit;
            padWrite(p + 0x44, 0u);
            const uint32_t fCfg = (idx < 4u && padFetchCfgSaved[idx]) ? padFetchCfgSaved[idx] : 0x000c0087u;
            padWrite(p + 0x48, fCfg);
            if (resetUbwc) padClearPipeErrors(p,isVig,idx);
        }
        const auto tr = static_cast<pad_dpu::Transfer>(transfer);
        const auto dstTr = padDstTransfer();
        const uint32_t fp16 = pf.isFp16 ? pad_dpu::fp16OpMode(tr, dstTr) : 0u;
        const uint32_t ucsc = (!pf.isFp16) ? pad_dpu::ucscOpMode(tr, dstTr) : 0u;
        if (fp16 || ucsc || (padPipeCpMask & cpBit)) {
            padWrite(p + 0x200u, fp16);
            padWrite(p + 0x700u, ucsc);
            if (fp16 || ucsc) padPipeCpMask |= cpBit;
            else padPipeCpMask &= ~cpBit;
        }
    }
    opd2404_dpu_setup_pipe_qos(isVig ? idx : (4u + idx), u.active, scaled, true, true);
}
void padProgramLayerState(const bool *active, const uint32_t *addr, const unsigned *stride,
                      const PadScanGeom *geom, const PadUbwcScanInfo *ubwc,
                      const pad_dpu::Video *video, const pad_dpu::rm::Plan &route, bool reuse,
                      const uint32_t *fmt = nullptr, const uint8_t *tr = nullptr,
                      const uint8_t *flip = nullptr, uint32_t bg = 0u) {
    const uint32_t bgraPat = (3u << 24) | (padPattern & 0xffffffu);
    const unsigned count = __builtin_popcount(route.activeMask);
    if (!reuse) {
        bool anyScaled = false;
        for (unsigned l = 0; l < kPadLayers; ++l)
            if (active[l] && geom[l].scaled()) { anyScaled = true; break; }
        const bool dpActive = (opd2404_dpu_power_refmask() & OPD2404_DPU_CLIENT_DP) != 0u;
        opd2404_dpu_update_perf(padActivePanelHz ? padActivePanelHz : 120u,
                                count ? count : 1u, anyScaled, padWbBusy || padWbArmed,
                                dpActive, padAnyUnderrun());
    }
    padDpuCount(padDpuPerf.layers[count]);
    const bool simpleFull = route.activeMask == 1 && geom[0] == padFullGeom && !video[0].enabled() &&
                            (!flip || !(flip[0] & 3u));
    const bool two = count == 2;
    bool anyFlip = false, anyWideOrHdr = false;
    uint32_t flipMaskSeen = 0u;
    for (unsigned l = 0; l < kPadLayers; ++l) {
        if (!active[l]) continue;
        if (flip && (flip[l] & 3u)) { anyFlip = true; flipMaskSeen |= (flip[l] & 3u); }
        if (geom[l].scaled()) padDpuCount(padDpuPerf.scaled);
        if (video[l].enabled()) {
            padDpuCount(video[l].ten ? padDpuPerf.video10 : padDpuPerf.video8);
            padDpuPerf.csc = video[l].matrix;
            if (video[l].ten) anyWideOrHdr = true;
            if (video[l].transfer == uint8_t(pad_dpu::Transfer::Pq) ||
                video[l].transfer == uint8_t(pad_dpu::Transfer::Hlg)) {
                padDpuCount(padDpuPerf.fmtHdr);
                anyWideOrHdr = true;
            }
        } else if (fmt) {
            if (fmt[l] == 0x6c313072u) { padDpuCount(padDpuPerf.fmt10); anyWideOrHdr = true; }
            else if (fmt[l] == 0x52476841u) { padDpuCount(padDpuPerf.fmtFp16); anyWideOrHdr = true; }
            if (tr && (tr[l] == uint8_t(pad_dpu::Transfer::Pq) || tr[l] == uint8_t(pad_dpu::Transfer::Hlg))) {
                padDpuCount(padDpuPerf.fmtHdr);
                anyWideOrHdr = true;
            }
        }
    }
    if (reuse) {
        uint32_t mask = 0u;
        for (unsigned k = 0; k < route.count; ++k) {
            const auto &it = route.items[k];
            const unsigned p = pad_dpu::rm::ssppBase(it.pipe);
            const bool vig = pad_dpu::rm::isVig(it.pipe);
            const unsigned l = it.layer;
            if (it.rect == 1u) {
                padWrite(p + 0x18u, addr[l]);
            } else if (video[l].enabled()) {
                padWrite(p + 0x14u, addr[l] + video[l].yBase);
                padWrite(p + 0x18u, addr[l] + video[l].uvBase);
            } else if (ubwc[l].active) {
                padWrite(p + 0x14u, addr[l] + ubwc[l].pixelOffset);
                padWrite(p + 0x1cu, addr[l]);
                padClearPipeErrors(p, vig, vig ? it.pipe : (it.pipe - 4u));
                if (vig && padGeomScaled(geom[l])) padDpuCount(padDpuPerf.scaledUbwc);
            } else {
                padWrite(p + 0x14u, addr[l]);
            }
            mask |= pad_dpu::rm::ctlFlushBit(it.pipe);
        }
        if (padApplyBorderAndDim(bg, padDimArgb, false)) mask |= 0x3c0u;
        if (anyFlip) { padDpuCount(padDpuPerf.flipFlips); padDpuPerf.flipBitsSeen |= flipMaskSeen; }
        if (padVigWasUbwc || padDmaWasUbwc)
            __atomic_fetch_add(&opd2404_dpu_ubwc_flips, 1u, __ATOMIC_RELAXED);
        if (two) __atomic_fetch_add(&opd2404_dpu_detach_stats[33], 1u, __ATOMIC_RELAXED);
        else if (!simpleFull) __atomic_fetch_add(&opd2404_dpu_detach_stats[2], 1u, __ATOMIC_RELAXED);
        padLastFlushMask = mask;
        __asm__ volatile("dsb sy" ::: "memory");
        padWrite(0x16018, mask);
        __asm__ volatile("dsb sy" ::: "memory");
        return;
    }
    padUpdateAutoDither(anyWideOrHdr);
    if (simpleFull && !padCustomMode) {
        const PadUbwcScanInfo &u = ubwc[0];
        const uint32_t f0 = fmt ? fmt[0] : 0u;
        const uint8_t t0 = tr ? tr[0] : 0u;
        for (unsigned i = 0; i < 4; ++i) {
            const unsigned p = padPipe(i);
            padProgramPipeSurface(p, true, i, addr[0], stride[0], bgraPat, u,
                                  padVigWasUbwc || padVigWasExtFmt, false, f0, t0);
        }
        uint32_t fMask = padPipeMask;
        if (padApplyBorderAndDim(bg, padDimArgb, false)) fMask |= 0x3c0u;
        padVigWasUbwc = u.active;
        padVigWasExtFmt = (f0 == 0x6c313072u || f0 == 0x52476841u || t0 != 0u);
        padUsedPipeMask = 0xfu;
        padUsedMrMask = 0u;
        padCurPlan = route;
        if (u.active) __atomic_fetch_add(&opd2404_dpu_ubwc_flips, 1u, __ATOMIC_RELAXED);
        padLastFlushMask = fMask | padShadowFlushMask;
        __asm__ volatile("dsb sy" ::: "memory");
        padWrite(0x16018, fMask);
        __asm__ volatile("dsb sy" ::: "memory");
        return;
    }
    if (!padDmaInited) padInitDmaPipes();
    if (route.usesDma45 && !padDma45Inited) padInitDma45();
    (void)padApplyBorderAndDim(bg, padDimArgb, false);
    const bool dpActive = opd2404_dpu_rm_dp_active();
    uint32_t fetchActive = 0u;
    uint32_t flushMask = (1u << 17) | 0x3c0u;
    for (unsigned pi = 0; pi < pad_dpu::rm::kNumPipes; ++pi) {
        if ((padUsedMrMask & (1u << pi)) && !(route.mrPipeMask & (1u << pi)) && (pi < 8u || !dpActive)) {
            padWrite(pad_dpu::rm::ssppBase(pi) + 0x170u, 0u);
            flushMask |= pad_dpu::rm::ctlFlushBit(pi);
        }
    }
    bool vigUbwc = false, dmaUbwc = false, vigTop = false;
    uint32_t ext[4][5]{};
    for (unsigned m = 0; m < 4u; ++m) ext[m][0] = (1u << 24);
    for (unsigned k = 0; k < route.count; ++k) {
        const auto &it = route.items[k];
        if (it.rect != 0u || !pad_dpu::rm::isVig(it.pipe)) continue;
        const unsigned i = it.pipe;
        const unsigned vigLayer = it.layer;
        const auto &v = video[vigLayer];
        const bool yuv = v.enabled();
        vigUbwc |= ubwc[vigLayer].active;
        vigTop |= it.stage >= 6u;
        if (!yuv && (padCscMask & (1u << i))) {
            padWrite(padPipe(i)+0x1a00, 0);
            padCscMask &= ~(1u<<i);
        }
        const PadScanGeom &g = geom[vigLayer];
        const bool scaled = padGeomScaled(g) || yuv;
        if (scaled && ubwc[vigLayer].active) padDpuCount(padDpuPerf.scaledUbwc);
        const uint32_t stepX = scaled ? static_cast<uint32_t>((uint64_t(g.sw) << 21) / g.dw) : (1u << 21);
        const uint32_t stepY = scaled ? static_cast<uint32_t>((uint64_t(g.sh) << 21) / g.dh) : (1u << 21);
        // Stock SM8650 libqseed3.so (QSEED3_V1_9_LITE, hw ver 0x3003) + msm_drm sde_hw_setup_scaler3:
        //   - cal_init_phase_core: pixel-center aligned start phase + 1/128 (0x4000) rounding bias
        //   - left_tap = 5, top_tap = 1, base_preload_h = 12, base_preload_v = 4
        //   - SW_PIX_EXT overfetch (left_ftch/right_ftch) supplies real neighbor pixels across
        //     interior VIG slice boundaries (x=750, 1500, 2250); repeats are zero because QSEED4
        //     handles edge repeat internally via preload_x = left_ftch - left_ext + 12 and
        //     preload_y = top_ftch - top_ext + 4, with QSEED3_SRC_SIZE = REQ_PIXELS.
        const int64_t gInitX = scaled ? (((int64_t(stepX) - (1LL << 21)) >> 1) + 0x4000LL) : 0LL;
        const int64_t gInitY = scaled ? (((int64_t(stepY) - (1LL << 21)) >> 1) + 0x4000LL) : 0LL;
        const auto qseedLeftExt = [](int64_t initPhase, int32_t tap) -> int32_t {
            const int64_t clean = initPhase & ~0x7fffLL;
            const int64_t need = clean - (int64_t(tap) << 21);
            if (need < 0) return static_cast<int32_t>((-need + 0x1fffffLL) >> 21);
            return -static_cast<int32_t>(need >> 21);
        };
        const auto qseedRightExt = [](int64_t initPhase, uint32_t outLen, uint32_t step, uint32_t srcLen, int32_t tap) -> int32_t {
            const int64_t endDiff = initPhase + int64_t(outLen - 1u) * int64_t(step) - (int64_t(srcLen - 1u) << 21);
            const int64_t clean = (endDiff & ~0x7fffLL) + (int64_t(tap) << 21) + ((endDiff & 0x1f8000LL) == 0 ? (1LL << 21) : 0LL);
            if (clean > 0) return static_cast<int32_t>((clean + 0x1fffffLL) >> 21);
            return -static_cast<int32_t>((-clean) >> 21);
        };
        {
            const unsigned p = padPipe(i);
            const unsigned q = p + 0xa00;
            const uint32_t ox0 = it.ox0, ox1 = it.ox1;
            const uint8_t fl = flip ? (flip[vigLayer] & 3u) : 0u;
            flushMask |= pad_dpu::rm::ctlFlushBit(it.pipe);
            fetchActive |= pad_dpu::rm::fetchActiveBit(it.pipe);
            const uint32_t outX = ox0 - padPairX0(it.slice), outY = g.dy, outW = ox1 - ox0, outH = g.dh;
            uint32_t srcX = 0, srcY = g.sy, srcW = 0, srcH = g.sh;
            uint32_t initX = 0, initY = 0;
            uint32_t peLr = 0, peTb = 0, reqW = 0, reqH = g.sh;
            uint32_t preloadX = 4u, preloadY = 2u;
            uint32_t uvPhaseX=0, uvPhaseY=0, uvPe=0, uvSize=0, uvLoadX=0, uvLoadY=0;
            if (!scaled) {
                srcX = (fl & 1u) ? (g.sx + g.sw - (ox1 - g.dx)) : (g.sx + (ox0 - g.dx));
                srcW = outW;
                reqW = srcW;
            } else {
                const bool hFlip = (fl & 1u) != 0u;
                const uint32_t m0 = hFlip ? (g.dw - (ox1 - g.dx)) : (ox0 - g.dx);
                const uint32_t m1 = hFlip ? (g.dw - (ox0 - g.dx)) : (ox1 - g.dx);
                const int64_t p0 = gInitX + int64_t(m0) * int64_t(stepX);
                int64_t relX0s = p0 >> 21;
                if (relX0s < 0) relX0s = 0;
                if (relX0s >= int64_t(g.sw)) relX0s = int64_t(g.sw) - 1;
                if (yuv) relX0s &= ~1LL;
                const uint32_t relX0 = static_cast<uint32_t>(relX0s);
                const int64_t pEnd = gInitX + int64_t(m1 - 1u) * int64_t(stepX);
                int64_t relX1s = (pEnd >> 21) + 1;
                if (relX1s <= relX0s) relX1s = relX0s + 1;
                if (yuv) relX1s = (relX1s + 1) & ~1LL;
                if (relX1s > int64_t(g.sw)) relX1s = int64_t(g.sw);
                const uint32_t relX1 = static_cast<uint32_t>(relX1s);
                srcX = g.sx + relX0;
                srcW = relX1 - relX0;

                const int64_t pipeInitX = hFlip
                    ? ((int64_t(relX1 - 1u) << 21) - pEnd)
                    : (p0 - (int64_t(relX0) << 21));
                initX = static_cast<uint32_t>(pipeInitX & 0x1fffffLL);
                initY = static_cast<uint32_t>(gInitY & 0x1fffffLL);

                const int32_t leftExt = qseedLeftExt(pipeInitX, 5);
                const int32_t rightExt = qseedRightExt(pipeInitX, outW, stepX, srcW, 5);
                const int32_t availLeft = static_cast<int32_t>(relX0);
                const int32_t availRight = static_cast<int32_t>(g.sw - relX1);
                const int32_t qAvailL = hFlip ? availRight : availLeft;
                const int32_t qAvailR = hFlip ? availLeft : availRight;
                int32_t qLeftFtch = (leftExt > 0) ? (leftExt < qAvailL ? leftExt : qAvailL) : leftExt;
                int32_t qRightFtch = (rightExt > 0) ? (rightExt < qAvailR ? rightExt : qAvailR) : rightExt;
                if (qLeftFtch < -int32_t(srcW - 1u)) qLeftFtch = -int32_t(srcW - 1u);
                if (qRightFtch < -int32_t(srcW - 1u)) qRightFtch = -int32_t(srcW - 1u);
                if (int32_t(srcW) + qLeftFtch + qRightFtch < 1) { qLeftFtch = 0; qRightFtch = 0; }
                const int32_t memLeftFtch = hFlip ? qRightFtch : qLeftFtch;
                const int32_t memRightFtch = hFlip ? qLeftFtch : qRightFtch;
                reqW = static_cast<uint32_t>(int32_t(srcW) + memLeftFtch + memRightFtch);
                // SSPP_SW_PIX_EXT_C*_LR (sde_hw_sspp_setup_pe_config / dpu_hw_sspp_v13):
                //   [31:24]=right_ftch, [23:16]=right_rpt(0), [15:8]=left_ftch, [7:0]=left_rpt(0)
                peLr = ((static_cast<uint32_t>(memRightFtch) & 0xffu) << 24) |
                       ((static_cast<uint32_t>(memLeftFtch) & 0xffu) << 8);

                const int32_t topExt = qseedLeftExt(gInitY, 1);
                peTb = 0u;
                reqH = srcH;

                int32_t plX = qLeftFtch - leftExt + 12;
                int32_t plY = -topExt + 4;
                if (plX < 1) plX = 1;
                if (plX > 127) plX = 127;
                if (plY < 1) plY = 1;
                if (plY > 127) plY = 127;
                preloadX = static_cast<uint32_t>(plX);
                preloadY = static_cast<uint32_t>(plY);
                if (yuv) {
                    // Calculate CbCr taps in the subsampled coordinate
                    // system before masking the signed phase. Halving
                    // the encoded luma phase loses one bit at seams.
                    const int64_t x = (pipeInitX >> 1) - (1LL<<19);
                    const int64_t y = (gInitY >> 1) - (1LL<<19);
                    uvPhaseX = uint32_t(x) & 0x1fffffu;
                    uvPhaseY = uint32_t(y) & 0x1fffffu;
                    const int32_t le = qseedLeftExt(x, 5);
                    const int32_t re = qseedRightExt(x, outW, stepX/2, srcW/2, 5);
                    const int32_t qLeft = le < 0 ? 0 : (le < qAvailL/2 ? le : qAvailL/2);
                    const int32_t qRight = re < 0 ? 0 : (re < qAvailR/2 ? re : qAvailR/2);
                    const int32_t memLeft = hFlip ? qRight : qLeft;
                    const int32_t memRight = hFlip ? qLeft : qRight;
                    uvPe = (uint32_t(memLeft)<<8) | (uint32_t(memRight)<<24);
                    uvSize = ((srcH/2)<<16) | (srcW/2 + memLeft + memRight);
                    uvLoadX = uint32_t(12 + qLeft - le);
                    uvLoadY = uint32_t(4 - qseedLeftExt(y, 1));
                }
            }
            const uint32_t srcSize = (srcH << 16) | srcW;
            const uint32_t reqSize = (reqH << 16) | reqW;
            padWrite(p + 0x00, srcSize);
            padWrite(p + 0x08, (srcY << 16) | srcX);
            padWrite(p + 0x0c, (outH << 16) | outW);
            padWrite(p + 0x10, (outY << 16) | outX);
            // SM8650 (DPU 10.0) requires MDSS_MDP_OP_PE_OVERRIDE (BIT 31) and explicit
            // SW_PIX_EXT programming on every active pipe (both unscaled and scaled).
            if (yuv) {
                padProgramVideo(i, addr[vigLayer], v);
                if (fl) {
                    padWrite(p + 0x38u, padRead(p + 0x38u) | ((fl & 1u) ? (1u << 13) : 0u) | ((fl & 2u) ? (1u << 14) : 0u));
                    padPipeFlipMask |= (1u << i);
                } else {
                    padPipeFlipMask &= ~(1u << i);
                }
                padCscMask |= 1u << i;
                if (v.transfer != 0u || padDstTransfer() != pad_dpu::Transfer::Sdr) padPipeCpMask |= (1u << i);
                else padPipeCpMask &= ~(1u << i);
            } else {
                const uint32_t flFmt = fmt ? fmt[vigLayer] : 0u;
                const uint8_t tl = tr ? tr[vigLayer] : 0u;
                padProgramPipeSurface(p, true, i, addr[vigLayer], stride[vigLayer], bgraPat,
                                      ubwc[vigLayer], true, scaled, flFmt, tl, fl);
            }
            if (!(route.mrPipeMask & (1u << it.pipe))) padWrite(p + 0x170u, 0u);
            padWrite(p + 0x100, peLr);
            padWrite(p + 0x104, peTb);
            padWrite(p + 0x108, reqSize);
            padWrite(p + 0x110, yuv ? uvPe : peLr);
            padWrite(p + 0x114, peTb);
            padWrite(p + 0x118, yuv ? uvSize : reqSize);
            padWrite(p + 0x120, peLr);
            padWrite(p + 0x124, peTb);
            padWrite(p + 0x128, reqSize);
            if (scaled) {
                const uint32_t preloadReg = ((yuv ? uvLoadY : preloadY) << 24) |
                                            ((yuv ? uvLoadX : preloadX) << 16) | (preloadY << 8) | preloadX;
                padWrite(q + 0x90, initX & 0x1fffffu);
                padWrite(q + 0x94, initY & 0x1fffffu);
                padWrite(q + 0x98, yuv ? uvPhaseX : initX);
                padWrite(q + 0x9c, yuv ? uvPhaseY : initY);
                padWrite(q + 0x10, stepX & 0xffffffu);
                padWrite(q + 0x14, stepY & 0xffffffu);
                padWrite(q + 0x18, yuv ? (stepX/2u) : stepX);
                padWrite(q + 0x1c, yuv ? (stepY/2u) : stepY);
                padWrite(q + 0x20, preloadReg);
                padWrite(q + 0x40, reqSize);
                padWrite(q + 0x44, yuv ? uvSize : reqSize);
                padWrite(q + 0x48, (outH << 16) | outW);
                // EN | BIL(3)<<16 | NON_DX(BIT14) | ALPHA_EN(BIT10) | ALPHA_BIL(1)<<29
                const uint32_t vFmt = fmt ? fmt[vigLayer] : 0u;
                const bool isDx = v.ten || vFmt == 0x6c313072u || vFmt == 0x52476841u;
                padWrite(q + 0x04, 1u | (3u<<16) | (isDx ? 0u : 1u<<14) |
                         (yuv ? (1u<<12) | (3u<<24) : (1u<<10) | (1u<<29)));
            } else {
                padWrite(q + 0x04, padQseedOpSaved[i]);
            }
        }
    }
    // Program DMA0..5 REC0 items, then SmartDMA v2.5 REC1 items (after REC0 sets YSTRIDE0[15:0]).
    for (unsigned k = 0; k < route.count; ++k) {
        const auto &it = route.items[k];
        if (it.rect != 0u || pad_dpu::rm::isVig(it.pipe)) continue;
        const unsigned dIdx = it.pipe - 4u;
        const unsigned dmaLayer = it.layer;
        dmaUbwc |= ubwc[dmaLayer].active;
        const PadScanGeom &g = geom[dmaLayer];
        const uint8_t fl = flip ? (flip[dmaLayer] & 3u) : 0u;
        fetchActive |= pad_dpu::rm::fetchActiveBit(it.pipe);
        flushMask |= pad_dpu::rm::ctlFlushBit(it.pipe);
        const unsigned d = padDma(dIdx);
        const uint32_t outX = it.ox0 - padPairX0(it.slice), outY = g.dy;
        const uint32_t outW = it.ox1 - it.ox0, outH = g.dh;
        const uint32_t srcX = (fl & 1u) ? (g.sx + g.sw - (it.ox1 - g.dx)) : (g.sx + (it.ox0 - g.dx));
        const uint32_t srcSize = (outH << 16) | outW;
        padWrite(d + 0x00, srcSize);
        padWrite(d + 0x08, (g.sy << 16) | srcX);
        padWrite(d + 0x0c, srcSize);
        padWrite(d + 0x10, (outY << 16) | outX);
        padProgramPipeSurface(d, false, dIdx, addr[dmaLayer], stride[dmaLayer], bgraPat,
                              ubwc[dmaLayer], true, false,
                              fmt ? fmt[dmaLayer] : 0u, tr ? tr[dmaLayer] : 0u, fl);
        padWrite(d + 0x100, 0u); padWrite(d + 0x104, 0u); padWrite(d + 0x108, srcSize);
        padWrite(d + 0x110, 0u); padWrite(d + 0x114, 0u); padWrite(d + 0x118, srcSize);
        padWrite(d + 0x120, 0u); padWrite(d + 0x124, 0u); padWrite(d + 0x128, srcSize);
        if (!(route.mrPipeMask & (1u << it.pipe))) padWrite(d + 0x170u, 0u);
    }
    for (unsigned k = 0; k < route.count; ++k) {
        const auto &it = route.items[k];
        if (it.rect != 1u) continue;
        const unsigned l = it.layer;
        const unsigned p = pad_dpu::rm::ssppBase(it.pipe);
        const PadScanGeom &g = geom[l];
        const uint32_t outX = it.ox0 - padPairX0(it.slice), outW = it.ox1 - it.ox0, outH = it.oy1 - it.oy0;
        const uint32_t srcX = g.sx + (it.ox0 - g.dx);
        const uint32_t sz = (outH << 16) | outW;
        pad_dpu::PixelFormat pf{padFormat, bgraPat, 4u, false, false, false};
        const uint32_t f = fmt ? fmt[l] : 0u;
        if (f && f != 0x42475241u && f != 0x26424741u)
            (void)pad_dpu::decodePixelFormat(f, 0u, padFormat, padPattern, pf);
        padWrite(p + 0x160u, sz);
        padWrite(p + 0x164u, (it.oy0 << 16) | outX);
        padWrite(p + 0x16cu, sz);
        padWrite(p + 0x168u, (g.sy << 16) | srcX);
        padWrite(p + 0x174u, pf.srcFormat);
        padWrite(p + 0x178u, pf.unpackPattern);
        padWrite(p + 0x17cu, 1u << 31);
        padWrite(p + 0x18u, addr[l]);
        padWrite(p + 0x24u, (padRead(p + 0x24u) & 0xffffu) | ((stride[l] & 0xffffu) << 16));
        padWrite(p + 0x170u, (it.mrMode == pad_dpu::rm::kTimeMx) ? 7u : 3u);
        flushMask |= pad_dpu::rm::ctlFlushBit(it.pipe);
    }
    for (unsigned i = 0; i < 4u; ++i) {
        if (!(route.pipeMask & (1u << i))) {
            padWrite(padPipe(i) + 0xa04u, padQseedOpSaved[i]);
            if (padCscMask & (1u << i)) { padWrite(padPipe(i) + 0x1a00u, 0u); padCscMask &= ~(1u << i); }
        }
    }
    for (unsigned k = 0; k < route.count; ++k) {
        const auto &it = route.items[k];
        if (padVig1OutXy == 750u) {
            const unsigned baseLm = (it.slice / 2u) * 2u;
            pad_dpu::rm::encodeStage(it.pipe, it.rect, it.stage, ext[baseLm]);
            pad_dpu::rm::encodeStage(it.pipe, it.rect, it.stage, ext[baseLm + 1u]);
        } else {
            pad_dpu::rm::encodeStage(it.pipe, it.rect, it.stage, ext[it.slice]);
        }
    }
    for (unsigned m = 0; m < 4u; ++m) {
        padWrite(0x16000u + m * 4u, ext[m][0]);
        padWrite(0x16040u + m * 4u, ext[m][1]);
        padWrite(0x16070u + m * 4u, ext[m][2]);
        padWrite(0x160a0u + m * 4u, ext[m][3]);
        padWrite(0x160b8u + m * 4u, ext[m][4]);
    }
    for (unsigned pi = 0; pi < pad_dpu::rm::kNumPipes; ++pi) {
        if ((padUsedPipeMask & (1u << pi)) && !(route.pipeMask & (1u << pi)) && (pi < 8u || !dpActive))
            flushMask |= pad_dpu::rm::ctlFlushBit(pi);
    }
    padWrite(0x160fc, fetchActive);
    padCustomMode = !simpleFull;
    padDmaWasActive = (route.pipeMask & 0x3f0u) != 0u;
    padUsedPipeMask = route.pipeMask;
    padUsedMrMask = route.mrPipeMask;
    padCurPlan = route;
    padVigWasOnTop = vigTop;
    padVigWasUbwc = vigUbwc;
    padDmaWasUbwc = dmaUbwc;
    if (route.borrowed) padDpuCount(padDpuPerf.rmBorrows);
    if (route.usesDma45) padDpuCount(padDpuPerf.rmDma45);
    if (route.usesMr) padDpuCount(padDpuPerf.rmMultiRect);
    if (anyFlip) { padDpuCount(padDpuPerf.flipFlips); padDpuPerf.flipBitsSeen |= flipMaskSeen; }
    if (padVigWasUbwc || padDmaWasUbwc) __atomic_fetch_add(&opd2404_dpu_ubwc_flips, 1u, __ATOMIC_RELAXED);
    if (two) __atomic_fetch_add(&opd2404_dpu_detach_stats[33], 1u, __ATOMIC_RELAXED);
    else if (!simpleFull) __atomic_fetch_add(&opd2404_dpu_detach_stats[2], 1u, __ATOMIC_RELAXED);
    padLastFlushMask = flushMask | padShadowFlushMask;
    __asm__ volatile("dsb sy" ::: "memory");
    padWrite(0x16018, flushMask);
    __asm__ volatile("dsb sy" ::: "memory");
}
void padProgramLayers(const bool *active, const uint32_t *addr, const unsigned *stride,
                      const PadScanGeom *geom, const PadUbwcScanInfo *ubwc,
                      const pad_dpu::Video *video, const pad_dpu::rm::Plan &route,
                      const uint32_t *fmt = nullptr, const uint8_t *tr = nullptr,
                      const uint8_t *flip = nullptr, uint32_t bg = 0u) {
    const auto began=mach_absolute_time();
    const auto writes=padRegWrites;
    const pad_dpu::FetchLayout previous{padCurActive,padCurStride,padCurGeom,padCurUbwcInfo,padCurVideo,padCurFormat,padCurTransfer};
    const pad_dpu::FetchLayout requested{active,stride,geom,ubwc,video,fmt,tr};
    bool flipSame = true;
    for (unsigned l = 0; l < kPadLayers; ++l)
        if (active[l] && (flip ? flip[l] : 0u) != padCurFlip[l]) { flipSame = false; break; }
    // Only the two-interface latch publishes a reusable register image.
    // Cursor-only updates, cancellation and timing changes invalidate it.
    padLayoutQueued=padPending && !padCanceled && !padChangingMode && !padBlanked && route.activeMask;
    const bool reuse=padLayoutQueued && padLayoutLatched && !padShadowFlushMask &&
        padCurPlan.count > 0 && !(padCurPlan.usesDma45 && opd2404_dpu_rm_dp_active()) &&
        flipSame && bg == padCurBg &&
        &opd2404_dpu_reuse_layout && __atomic_load_n(&opd2404_dpu_reuse_layout,__ATOMIC_RELAXED) &&
        requested.matches(previous);
    padLayoutLatched=false;
    padProgramLayerState(active,addr,stride,geom,ubwc,video,reuse ? padCurPlan : route,reuse,fmt,tr,flip,bg);
    const auto elapsed=mach_absolute_time()-began;
    unsigned kind=0;
    for (unsigned i=0;i<kPadLayers;++i) if (active[i]) {
        if (video[i].enabled()) { kind=2; break; }
        if (geom[i].scaled()) kind=1;
    }
    auto &p=padPrograms[kind][reuse ? 1 : 0];
    __atomic_fetch_add(&p.writes,uint32_t(padRegWrites-writes),__ATOMIC_RELAXED);
    __atomic_fetch_add(&p.ticks,elapsed,__ATOMIC_RELAXED);
    __atomic_fetch_add(&p.calls,1ull,__ATOMIC_RELAXED);
}
void padProgram(bool tail, uint32_t directAddress = 0, unsigned directStride = 0,
                PadUbwcScanInfo directUbwc = {}, uint32_t directFormat = 0u, uint8_t directTransfer = 0u) {
    if (directAddress) {
        const bool active[kPadLayers] = {true, false};
        const uint32_t addr[kPadLayers] = {directAddress, 0u};
        const unsigned stride[kPadLayers] = {directStride, 0u};
        const PadScanGeom geom[kPadLayers] = {padFullGeom, padFullGeom};
        const PadUbwcScanInfo ubwc[kPadLayers] = {directUbwc, {}};
        const uint32_t fmts[kPadLayers] = {directFormat, 0u};
        const uint8_t trs[kPadLayers] = {directTransfer, 0u};
        pad_dpu::Video video[kPadLayers]{};
        pad_dpu::rm::LayerCaps caps[kPadLayers]{};
        padBuildRmCaps(active, geom, video, ubwc, fmts, trs, nullptr, caps);
        pad_dpu::rm::Plan route{};
        if (pad_dpu::rm::allocate(active, geom, video, caps, !opd2404_dpu_rm_dp_active(),
                                  padVig1OutXy == 750u, route))
            padProgramLayers(active, addr, stride, geom, ubwc, video, route, fmts, trs, nullptr, 0u);
        return;
    }
    if (padPipeCpMask) {
        const bool dpActive = opd2404_dpu_rm_dp_active();
        for (unsigned i = 0; i < 6u; ++i) {
            if (i < 4u && (padPipeCpMask & (1u << i))) { padWrite(padPipe(i) + 0x200u, 0u); padWrite(padPipe(i) + 0x700u, 0u); }
            if ((i < 4u || !dpActive) && (padPipeCpMask & (1u << (4u + i)))) { padWrite(padDma(i) + 0x200u, 0u); padWrite(padDma(i) + 0x700u, 0u); }
        }
        padPipeCpMask = 0u;
    }
    if (padPipeFlipMask) {
        const bool dpActive = opd2404_dpu_rm_dp_active();
        for (unsigned i = 0; i < 6u; ++i) {
            if (i < 4u && (padPipeFlipMask & (1u << i))) padWrite(padPipe(i) + 0x38u, padOpModeSaved[i] | (1u << 31));
            if ((i < 4u || !dpActive) && (padPipeFlipMask & (1u << (4u + i)))) padWrite(padDma(i) + 0x38u, 1u << 31);
        }
        padPipeFlipMask = 0u;
    }
    padUpdateAutoDither(false);
    padVigWasExtFmt = false;
    padLayoutQueued=padLayoutLatched=false;
    if (padCscMask) {
        for (unsigned i=0; i<4; ++i) if (padCscMask & (1u<<i)) padWrite(padPipe(i)+0x1a00, 0);
        padCscMask = 0;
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
            padWrite(0x160a0 + i * 4, 0u);
            padWrite(0x160b8 + i * 4, 0u);
        }
        const bool dpActive = opd2404_dpu_rm_dp_active();
        for (unsigned pi = 0; pi < pad_dpu::rm::kNumPipes; ++pi) {
            if ((padUsedMrMask & (1u << pi)) && (pi < 8u || !dpActive))
                padWrite(pad_dpu::rm::ssppBase(pi) + 0x170u, 0u);
            if ((padUsedPipeMask & (1u << pi)) && pi >= 4u && (pi < 8u || !dpActive))
                flushMask |= pad_dpu::rm::ctlFlushBit(pi);
        }
        padWrite(0x160fc, 0xf0000u);
        flushMask |= (padDmaWasActive ? padDmaPipeMask : 0u) | (1u << 17) | 0x3c0u;
        padCustomMode = false;
        padDmaWasActive = false;
        padVigWasOnTop = false;
        padUsedPipeMask = 0xfu;
        padUsedMrMask = 0u;
        padCurPlan = {};
    }
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned p = padPipe(i);
        padWrite(p + 0x14, address);
        padWrite(p + 0x24, stride);
        // sde_hw_sspp_setup_format, interleaved RGB888: tight, three 8-bit components.
        padWrite(p + 0x30, fmt);
        padWrite(p + 0x34, pat);
        if (padVigWasUbwc) {
            padWrite(p + 0x18, 0u);
            padWrite(p + 0x1c, 0u);
            padWrite(p + 0x20, 0u);
            padWrite(p + 0x28, 0u);
            padWrite(p + 0x38, padOpModeSaved[i] | (1u << 31));
            padWrite(p + 0x44, 0u);
            padWrite(p + 0x48, padFetchCfgSaved[i] ? padFetchCfgSaved[i] : 0x000c0087u);
            padClearPipeErrors(p,true,i);
        }
    }
    padVigWasUbwc = false;
    padDmaWasUbwc = false;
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
    padReleaseReservations();
    padRecoveryStage = 0;
    if (isDirect && padCommitDirect && padOverlapEnabled() && activateOnlyPendingSwap(request)) {
        padActiveRequest = request;
        __atomic_fetch_add(&opd2404_committed_swaps[0], 1, __ATOMIC_RELAXED);
    }
    padArmVblank();
    ++opd2404_flip_stats[1];
    const bool irqTiming = padVblankSource && padVblankMisses < 2;
    padTimer->setTimeoutUS(irqTiming ? (1200000u / padActivePanelHz) : 200u);
}
void padWatchScanout(unsigned i,int slot) {
    const bool watch=slot>=0 && !padNextVideo[i].enabled() &&
        (padNextGeom[i].scaled() || padSlotCompMem[slot]!=nullptr);
    const uint64_t key=watch ? directSlots[slot].physical : 0;
    if (watch) {
        padArmedSlots|=1u<<slot;
        padDpuCount(padPlaneUse.armed);
        if (!padNextUbwcInfo[i].active) padDpuCount(padPlaneUse.linear);
        if (key==__atomic_load_n(padPlaneUse.shown+i,__ATOMIC_ACQUIRE)) padDpuCount(padPlaneUse.repeated);
    }
    __atomic_store_n(padPlaneUse.next+i,key,__ATOMIC_RELEASE);
    __atomic_store_n(padPlaneUse.anchors+i,watch && padSlotCompMem[slot] ? padSlotIosPa0[slot] : 0,__ATOMIC_RELEASE);
}
void padWatchLatch(bool clear) {
    padLayoutLatched=padLayoutQueued && !clear && !padCanceled && !padLate &&
                     !padRecoveryStage && !padBlanked && !padChangingMode;
    padLayoutQueued=false;
    if (clear) padReleaseReservations();
    bool released=false;
    for (unsigned i=0; i<kPadLayers; ++i) {
        const auto pending=__atomic_load_n(padPlaneUse.next+i,__ATOMIC_ACQUIRE);
        const auto shown=__atomic_load_n(padPlaneUse.shown+i,__ATOMIC_ACQUIRE);
        released |= clear ? (shown || pending) : (shown && shown!=pending);
        __atomic_store_n(padPlaneUse.shown+i,clear ? 0 : pending,__ATOMIC_RELEASE);
        __atomic_store_n(padPlaneUse.next+i,0,__ATOMIC_RELEASE);
        if (clear) __atomic_store_n(padPlaneUse.anchors+i,0,__ATOMIC_RELEASE);
    }
    padScanningSlots=clear ? 0 : padArmedSlots;
    padArmedSlots=0;
    padPublishScanoutKeys();
    if (released && opd2404_scanout_released) opd2404_scanout_released();
}
void padSubmit(const OriginalLegacySwapRequest *request, int slot = -1, unsigned stride = 0,
               uint32_t fourcc = 0u, uint8_t transfer = 0u) {
    if (padBlanked || !padDisplayBusLive()) {
        padReleaseReservations();
        native_legacy_transfer_observed(kIOReturnSuccess, request, 0);
        finishTransfer(request, true);
        return;
    }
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
    const PadUbwcScanInfo u = (slot >= 0) ? padQuerySlotUbwc(slot, stride, padFullGeom) : PadUbwcScanInfo{};
    padNextUbwcInfo[0] = u;
    padNextUbwcInfo[1] = {};
    padNextUbwc = u.active;
    for (unsigned l=0; l<kPadLayers; ++l) {
        padNextVideo[l] = {};
        padNextFormat[l] = (l == 0 && slot >= 0) ? fourcc : 0u;
        padNextTransfer[l] = (l == 0 && slot >= 0) ? transfer : 0u;
        padNextFlip[l] = 0u;
        if (l < 2) continue;
        padExtraPending[l-2] = -1;
        padExtraStride[l-2] = 0;
        OSSafeReleaseNULL(padExtraNext[l-2]);
        padNextUbwcInfo[l] = {};
        padNextActive[l] = false;
    }
    for (unsigned i = 0; i < 2; ++i) padFrame[i] = padRead(0x360ac + i * 0x1000);
    for (unsigned i=0;i<kPadLayers;++i) padWatchScanout(i,i==0 ? slot : -1);
    padNextBg = 0u;
    padProgram(padNextTail, slot >= 0 ? directSlots[slot].iova : 0, stride, u, fourcc, transfer);
    padFinishSubmitCommon(request, slot >= 0);
}
void padSubmitLayers(const OriginalLegacySwapRequest *request, const bool *active,
                     const int *slots, const unsigned *strides, const PadScanGeom *geoms,
                     const pad_dpu::Video *video, const PadSwapPlan &plan, const pad_dpu::rm::Plan &route,
                     const uint32_t *fmts = nullptr, const uint8_t *trs = nullptr,
                     const uint8_t *flips = nullptr) {
    if (padBlanked || !padDisplayBusLive()) {
        padReleaseReservations();
        native_legacy_transfer_observed(kIOReturnSuccess, request, 0);
        finishTransfer(request, true);
        return;
    }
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
    padNextUbwc = false;
    uint32_t addrs[kPadLayers]{};
    for (unsigned l=0; l<kPadLayers; ++l) {
        padNextActive[l] = active[l];
        padNextGeom[l] = geoms[l];
        padNextVideo[l] = video[l];
        padNextFormat[l] = (active[l] && fmts) ? fmts[l] : 0u;
        padNextTransfer[l] = (active[l] && trs) ? trs[l] : 0u;
        padNextFlip[l] = (active[l] && flips) ? flips[l] : 0u;
        if (l >= 2) {
            padExtraPending[l-2] = active[l] ? slots[l] : -1;
            padExtraStride[l-2] = active[l] ? strides[l] : 0;
        }
        if (active[l]) {
            addrs[l] = directSlots[slots[l]].iova;
            padNextUbwcInfo[l] = plan.layers[l].updated ? padQuerySlotUbwc(slots[l], strides[l], geoms[l]) :
                                                         padCurUbwcInfo[l];
            padNextUbwc |= padNextUbwcInfo[l].active;
        } else padNextUbwcInfo[l] = {};
    }
    for (unsigned i = 0; i < 2; ++i) padFrame[i] = padRead(0x360ac + i * 0x1000);
    for (unsigned i=0;i<kPadLayers;++i) padWatchScanout(i,active[i]?slots[i]:-1);
    padNextBg = plan.background;
    padProgramLayers(active, addrs, strides, geoms, padNextUbwcInfo, video, route,
                     padNextFormat, padNextTransfer, padNextFlip, plan.background);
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
    out[9] = (sampleHw && padDpu && padDisplayBusLive()) ? padRead(0x16018) : 0u;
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
    bool curScaled[kPadLayers]{};
    for (unsigned l=0; l<kPadLayers; ++l)
        curScaled[l] = padCurActive[l] && padGeomScaled(padCurGeom[l]);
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
        for (unsigned l = 0; l < kPadLayers; ++l) {
            const bool disableLayer = (((upd >> l) & 1u) != 0);
            plan.layers[l].active = disableLayer ? false : padCurActive[l];
            plan.layers[l].updated = disableLayer;
            plan.layers[l].geom = padCurGeom[l];
            plan.layers[l].video = padCurVideo[l];
            plan.layers[l].scaled = plan.layers[l].active && curScaled[l];
        }
        if (!padPlanRoute(plan)) return false;
    } else if (!plan.blank) {
        for (unsigned l = 0; l < kPadLayers; ++l) {
            if (!plan.layers[l].active || !plan.layers[l].updated) continue;
            // Video was validated with the real plane sizes in padExtractSwap.
            if (plan.layers[l].video.enabled()) continue;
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
            const bool fmtOk = plan.singleFull ? (nativeScanoutFormat(format, planes) &&
                (format != 0x6c313072u || (stride <= 0xffff && !(stride & 3) && memory && memory->getLength() <= 16384ull * 4096))) :
                (nativeDirectRgb(format, planes) && stride <= 0xffff && !(stride & 3) &&
                 stride * reqH <= UINT32_MAX && memory && memory->getLength() <= 16384ull * 4096);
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
    if (noNewerValidated) padRememberValidated(plan);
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
        finishTransfer(request, true);
        return true;
    }
    const bool dpuReady = padInitialize();
    if (!dpuReady || !padUseSlots || padBlanked) {
        opd2404_dpu_detach_stats[45] = 2u | ((dpuReady ? 1u : 0u) << 8) | ((padUseSlots ? 1u : 0u) << 9) | ((padBlanked ? 1u : 0u) << 10);
        native_legacy_transfer_observed(kIOReturnNotReady, request, 0);
        padUpdateLiveDiag(22u);
        finishTransfer(request, true);
        return true;
    }
    int slots[kPadLayers] = {-1, -1, -1, -1};
    unsigned strides[kPadLayers]{};
    PadScanGeom geoms[kPadLayers]{};
    pad_dpu::Video video[kPadLayers]{};
    uint32_t fmts[kPadLayers]{};
    uint8_t trs[kPadLayers]{};
    uint8_t flips[kPadLayers]{};
    for (unsigned l = 0; l < kPadLayers; ++l) flips[l] = plan.layers[l].flip;
    IOMemoryMap *views[kPadLayers]{};
    bool active[kPadLayers]{};
    for (unsigned l=0; l<kPadLayers; ++l) active[l] = plan.layers[l].active;
    const uint64_t mappingStart = nowUs();
    uint64_t cleanUsTotal = 0;
    bool ok = true;
    uint32_t failCode = 0;
    for (unsigned l = 0; l < kPadLayers && ok; ++l) {
        if (!active[l]) continue;
        if (!plan.layers[l].updated) {
            const int prevSlot = (l == 0) ? shownSlot : l == 1 ? padShownSlot1 : padExtraShown[l-2];
            IOMemoryMap *prevView = (l == 0) ? padShownView : l == 1 ? padShownView1 : padExtraView[l-2];
            if (!padCurActive[l] || prevSlot < 0 || !prevView) {
                active[l] = false;
                continue;
            }
            slots[l] = prevSlot;
            strides[l] = padCurStride[l];
            geoms[l] = padCurGeom[l];
            video[l] = padCurVideo[l];
            fmts[l] = padCurFormat[l];
            trs[l] = padCurTransfer[l];
            flips[l] = padCurFlip[l];
            prevView->retain();
            views[l] = prevView;
            continue;
        }
        OSObject *surf = plan.layers[l].surface;
        IOMemoryDescriptor *mem = native_legacy_surface_descriptor(surf);
        const auto &v = plan.layers[l].video;
        video[l] = v;
        const uint64_t st = v.enabled() ? v.yPitch : padSurfaceStride(surf);
        const uint64_t alloc = native_legacy_surface_allocation(surf);
        const PadScanGeom &g = plan.layers[l].geom;
        if (g.sx > UINT32_MAX - g.sw || g.sy > UINT32_MAX - g.sh) {
            failCode = 4u | (l << 8);
            ok = false;
            break;
        }
        const uint32_t reqW = g.sx + g.sw, reqH = g.sy + g.sh;
        const uint32_t lFmt = native_legacy_surface_format(surf);
        const uint32_t lPlanes = native_legacy_surface_planes(surf);
        fmts[l] = v.enabled() ? 0u : lFmt;
        trs[l] = v.enabled() ? v.transfer : padReadTransfer(surf, lFmt);
        if (!mem || !mem->metaCast("IOMemoryDescriptor") ||
            (!v.enabled() && !nativeDirectRgb(lFmt, lPlanes)) ||
            st > 0xffff || (st & 3) || st * reqH > UINT32_MAX ||
            native_legacy_surface_width(surf) < reqW || native_legacy_surface_height(surf) < reqH ||
            (v.enabled() ? (v.bytes > alloc || alloc > mem->getLength()) :
              !native_legacy_surface_bounds(reqW, reqH, st, alloc, mem->getLength()))) {
            failCode = 4u | (l << 8);
            ok = false;
            break;
        }
        noteSurface(surf, mem);
        const int slot = directSlot(surf, mem);
        if (slot < 0) { failCode = 5u | (l << 8); ok = false; break; }
        if (g.scaled()) {
            padDpuPerf.scaledFormat=native_legacy_surface_format(surf);
            padDpuPerf.scaledWidth=g.sw;
            padDpuPerf.scaledHeight=g.sh;
            padDpuPerf.scaledPitch=unsigned(st);
        }
        padAllocating |= 1u << slot;
        if (padSlotUbwc[slot].active && (v.enabled() || !padQuerySlotUbwc(slot, unsigned(st), g).active)) {
            failCode = 8u | (l << 8);
            ok = false;
            break;
        }
        IOMemoryMap *view = padMapSource(mem, true);
        if (!view || !view->getVirtualAddress() || view->getLength() < alloc) {
            OSSafeReleaseNULL(view);
            failCode = 6u | (l << 8);
            ok = false;
            break;
        }
        const uint64_t began = nowUs();
        const unsigned cleanLen = v.enabled() ? v.bytes : padDirectCleanBytes(directSlots[slot].physical, view->getLength(), static_cast<unsigned>(st * reqH));
        padCleanDirectScanout(request, slot, directSlots[slot].physical,
                              view->getVirtualAddress(), cleanLen);
        cleanUsTotal += nowUs() - began;
        slots[l] = slot;
        strides[l] = static_cast<unsigned>(st);
        geoms[l] = g;
        views[l] = view;
    }
    padAllocating = 0;
    opd2404_source_views[2] = static_cast<uint32_t>(nowUs() - mappingStart);
    opd2404_source_views[3] = static_cast<uint32_t>(cleanUsTotal);
    PadUbwcScanInfo candUbwc[kPadLayers]{};
    for (unsigned l = 0; l < kPadLayers; ++l) {
        if (ok && active[l] && slots[l] >= 0) {
            candUbwc[l] = plan.layers[l].updated ? padQuerySlotUbwc(slots[l], strides[l], geoms[l])
                                                 : padCurUbwcInfo[l];
        }
    }
    pad_dpu::rm::LayerCaps rmCaps[kPadLayers]{};
    padBuildRmCaps(active, geoms, video, candUbwc, fmts, trs, flips, rmCaps);
    pad_dpu::rm::Plan route{};
    if (ok && !pad_dpu::rm::allocate(active, geoms, video, rmCaps, !opd2404_dpu_rm_dp_active(),
                                     padVig1OutXy == 750u, route)) ok = false;
    if (ok && !route.activeMask) {
        for (auto &view : views) OSSafeReleaseNULL(view);
        padDraw(nullptr, 0, 0, false);
        native_legacy_frame_observed(1, 0, 0, 0, 0, 0);
        stat(8);
        note(8, -1, request);
        padSubmit(request);
        return true;
    }
    if (!ok) {
        padDpuCount(padDpuPerf.rejects);
        opd2404_dpu_detach_stats[45] = failCode ? failCode : 7u;
        for (auto &view : views) OSSafeReleaseNULL(view);
        native_legacy_transfer_observed(kIOReturnNoMemory, request, 0);
        finishTransfer(request, true);
        return true;
    }
    const bool cursorOnly = !(route.activeMask & ~3u) && !padCurActive[2] && !padCurActive[3] &&
                            !video[0].enabled() && !video[1].enabled() &&
                            !plan.layers[0].updated && active[0] && slots[0] >= 0 && slots[0] == shownSlot &&
                            (active[1] ? (padShownSlot1 >= 0 && slots[1] == padShownSlot1)
                                       : padShownSlot1 < 0);
    if (cursorOnly) {
        const uint32_t addrs[kPadLayers] = {
            directSlots[slots[0]].iova,
            (active[1] && slots[1] >= 0) ? directSlots[slots[1]].iova : 0u,
        };
        const PadUbwcScanInfo ubwcs[kPadLayers] = {
            padCurUbwcInfo[0],
            (active[1] && slots[1] >= 0)
                ? (plan.layers[1].updated ? padQuerySlotUbwc(slots[1], strides[1], geoms[1]) : padCurUbwcInfo[1])
                : PadUbwcScanInfo{},
        };
        padCurUbwcInfo[1] = ubwcs[1];
        padCurUbwc = ubwcs[0].active || ubwcs[1].active;
        padProgramLayers(active, addrs, strides, geoms, ubwcs, video, route, fmts, trs, flips, plan.background);
        padShadowFlushMask |= padLastFlushMask;
        padCurBg = plan.background;
        padCurVideo[1] = {};
        padCurFormat[1] = active[1] ? fmts[1] : 0u;
        padCurTransfer[1] = active[1] ? trs[1] : 0u;
        padCurFlip[1] = active[1] ? flips[1] : 0u;
        padCurActive[1] = active[1];
        padCurGeom[1] = geoms[1];
        padCurStride[1] = active[1] ? strides[1] : 0u;
        OSSafeReleaseNULL(views[0]);
        OSSafeReleaseNULL(views[1]);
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
    for (unsigned j=0; j<2; ++j) {
        OSSafeReleaseNULL(padExtraNext[j]);
        padExtraNext[j] = views[2+j];
    }
    padSubmitLayers(request, active, slots, strides, geoms, video, plan, route, fmts, trs, flips);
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
    if (padBlanked || !padDisplayBusLive()) {
        const auto *req = padPending;
        padPending = nullptr;
        padCanceled = false;
        padRecoveryStage = 0;
        padWatchLatch(true);
        if (padTimer) padTimer->cancelTimeout();
        native_legacy_transfer_observed(kIOReturnSuccess, req, 0);
        finishTransfer(req, true);
        return;
    }
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time() - padStart, &ns);
    const unsigned frame[] = {padRead(0x360ac), padRead(0x370ac)};
    if ((padRead(0x16018) & padLastFlushMask) || frame[0] == padFrame[0] || frame[1] == padFrame[1]) {
        if (ns > 50000000 && !padLate) { ++opd2404_flip_stats[3]; padLate = true; }
        // Re-arm the latched register bank without changing either page
        // table. A stale IRQ or one advancing half cannot retire a frame.
        if (padLate && !padRecoveryStage) {
            padRecoveryStage = 1;
            padDpuCount(padDpuPerf.retries);
            __asm__ volatile("dsb sy" ::: "memory");
            padWrite(0x16018, padLastFlushMask);
            __asm__ volatile("dsb sy" ::: "memory");
            padFrame[0] = frame[0];
            padFrame[1] = frame[1];
        } else if (ns > 120000000 && padRecoveryStage == 1 && padDsiHost[0] && padDsiHost[1]) {
            padRecoveryStage = 2;
            padApplyPeriods(*padTiming(padActivePanelHz));
            padLastFlushMask |= 1u << 31;
            padWrite(0x16018, padLastFlushMask);
            __asm__ volatile("dsb sy" ::: "memory");
            padFrame[0] = frame[0];
            padFrame[1] = frame[1];
        } else if (ns > 250000000 && padRecoveryStage < 3) {
            padRecoveryStage = 3;
            padDpuCount(padDpuPerf.stuck);
            padUpdateLiveDiag(31u);
            if (!__atomic_load_n(&opd2404_dpu_stuck_since_cnt, __ATOMIC_RELAXED)) {
                __atomic_store_n(&opd2404_dpu_stuck_since_cnt, padDpuRawCntpct(), __ATOMIC_RELEASE);
            }
            IOLog("OPD2404 DPU: latch stuck >250ms hz=%u fl=%#x/%#x fc=%u/%u\n",
                  padActivePanelHz, padRead(0x16018u), padLastFlushMask, frame[0], frame[1]);
            if (native_ufs_dpu_step) {
                native_ufs_dpu_step(31u, padActivePanelHz, frame[0], padRead(0x360b0u) & 0xffffu,
                                    padRead(0x16018u), padRead(0x1014u), padLastFlushMask);
            }
        }
        unsigned retryUs = padLate ? 16000 : 200;
        if (!padLate && frame[0] == padFrame[0] && frame[1] == padFrame[1] &&
            opd2404_panel_mode[1] == 120) {
            // Use the current FDT timing on both links. Sleep through the
            // middle of a scan instead of waking the IOKit loop every 200 us.
            const unsigned left = padRead(0x360b0) & 0xffff;
            const unsigned right = padRead(0x370b0) & 0xffff;
            const unsigned later = left > right ? left : right;
            const unsigned activeLines = padTiming(padActivePanelHz)->lines();
            const unsigned frameUs = (1000000u + padActivePanelHz / 2) / padActivePanelHz;
            if (left && right && later < activeLines &&
                later - (left < right ? left : right) <= 16) {
                const unsigned untilUs = (activeLines - later) * frameUs / activeLines;
                if (untilUs > 1000) retryUs = untilUs > 4000 ? 3200 : untilUs - 800;
            }
        }
        padTimer->setTimeoutUS(retryUs);
        return;
    }
    padWatchLatch(false);
    if (__atomic_load_n(&opd2404_dpu_stuck_since_cnt, __ATOMIC_RELAXED)) {
        __atomic_store_n(&opd2404_dpu_stuck_since_cnt, 0ULL, __ATOMIC_RELEASE);
    }
    if (padRecoveryStage) padDpuCount(padDpuPerf.rescued);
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
    padCurUbwcInfo[0] = padNextUbwcInfo[0];
    padCurUbwcInfo[1] = padNextUbwcInfo[1];
    padCurUbwc = padNextUbwc;
    padCurBg = padNextBg;
    OSSafeReleaseNULL(padShownView);
    padShownView = padNextView;
    padNextView = nullptr;
    OSSafeReleaseNULL(padShownView1);
    padShownView1 = padNextView1;
    padNextView1 = nullptr;
    for (unsigned l=0; l<kPadLayers; ++l) {
        padCurVideo[l] = padNextVideo[l];
        padCurFormat[l] = padNextFormat[l];
        padCurTransfer[l] = padNextTransfer[l];
        padCurFlip[l] = padNextFlip[l];
        if (l < 2) continue;
        const unsigned j=l-2;
        padExtraShown[j] = padExtraPending[j];
        padExtraPending[j] = -1;
        padCurActive[l] = padNextActive[l];
        padCurGeom[l] = padNextGeom[l];
        padCurStride[l] = padExtraStride[j];
        padCurUbwcInfo[l] = padNextUbwcInfo[l];
        OSSafeReleaseNULL(padExtraView[j]);
        padExtraView[j] = padExtraNext[j];
        padExtraNext[j] = nullptr;
    }
    const bool anyDirect = shownSlot >= 0 || padShownSlot1 >= 0 || padExtraShown[0] >= 0 || padExtraShown[1] >= 0;
    const auto nextLatches = __atomic_load_n(&opd2404_direct_latches, __ATOMIC_RELAXED) + 1u;
    if ((nextLatches & 63) == 1 && !padCurUbwc && !padCurVideo[0].enabled() &&
        padCurFormat[0] != 0x52476841u && padShownView && padCurStride[0] >= 12000 &&
        padShownView->getLength() >= uint64_t(padCurStride[0]) * 2060ULL) {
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
    const bool simpleSnap = (shownSlot >= 0 && padShownSlot1 < 0 && padShownView && !padCustomMode && !padCurUbwc);
    opd2404_scanout_latched(padTailShown ? padChunkBase : nullptr,
                            simpleSnap ? padCurStride[0] : anyDirect ? UINT32_MAX : padPitch,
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
    if (padHzGate) (void)padHzGate->runCommand(nullptr,reinterpret_cast<void *>(uintptr_t(PadEndCapture)));
    padStopPanelMonitor();
    padStopVblank();
    padWbRelease();
    padDscRelease();
    if (padQualified && !padDcsAsleep && padDisplayBusLive()) (void)padRestoreColor(true);
    padStopColor();
    padCancelTimedPresent();
    if (padTimedTimer) {
        if (auto *loop = getWorkLoop()) loop->removeEventSource(padTimedTimer);
        OSSafeReleaseNULL(padTimedTimer);
    }
    if (padTimer) {
        padTimer->cancelTimeout();
        if (padReady) getWorkLoop()->removeEventSource(padTimer);
    }
    if (padReady && !padDcsAsleep && padDisplayBusLive() &&
        (padPending || padTailShown || shownSlot >= 0 || padShownSlot1 >= 0 || padCustomMode)) padProgram(false);
    if (padUseSlots) {
        bool hasPinned = false;
        for (unsigned i=0; i<kDirectSlots; ++i) hasPinned |= padSlotPinned(int(i));
        const bool idle = !hasPinned || padWaitBootLatch();
        if (idle) padWatchLatch(true);
        for (unsigned i = 0; i < kDirectSlots; ++i) {
            auto &slot = directSlots[i];
            if (!slot.memory || (!idle && padSlotPinned(int(i)))) continue;
            if (!native_ufs_dpu_map(i, nullptr, 0)) continue;
            if (padSlotCompMem[i]) {
                padSlotCompMem[i]->complete();
                OSSafeReleaseNULL(padSlotCompMem[i]);
            } else {
                slot.memory->complete();
            }
            OSSafeReleaseNULL(slot.memory);
            OSSafeReleaseNULL(slot.surface);
            padSlotUncached[i] = false;
            padSlotUbwc[i] = {};
            padSlotIosPa0[i] = 0;
            if (&opd2404_set_dpu_scanout_slot) opd2404_set_dpu_scanout_slot(i, 0);
        }
        IOFreeData(directPages, 16384 * sizeof(uint64_t));
        directPages = nullptr;
        padUseSlots = false;
    }
    OSSafeReleaseNULL(padShownView);
    OSSafeReleaseNULL(padNextView);
    OSSafeReleaseNULL(padShownView1);
    OSSafeReleaseNULL(padNextView1);
    padShownSlot1 = padPendingSlot1 = -1;
    padDropExtraLayers();
    padCurActive[0] = padCurActive[1] = false;
    padNextActive[0] = padNextActive[1] = false;
    padValActive[0] = padValActive[1] = false;
    padValScaled[0] = padValScaled[1] = false;
    padClearValidatedPlans();
    padDmaInited = padDma45Inited = padDmaWasActive = padVigWasOnTop = padCustomMode = false;
    padUsedPipeMask = 0xfu; padUsedMrMask = 0u; padCurPlan = {};
    padVigWasUbwc = padDmaWasUbwc = padCurUbwc = padNextUbwc = false;
    padCurUbwcInfo[0] = padCurUbwcInfo[1] = {};
    padNextUbwcInfo[0] = padNextUbwcInfo[1] = {};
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
    opd2404_dpu_rm_register_release(nullptr);
    OSSafeReleaseNULL(padDpuMap);
    (void)opd2404_dpu_power_ref(OPD2404_DPU_CLIENT_INTERNAL, false);
    if (padHalfRow) { IOFreeData(padHalfRow, 12000); padHalfRow = nullptr; }
}
