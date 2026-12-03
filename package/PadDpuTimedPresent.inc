// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2404 Batch 2 display pacing & async swap retirement:
// 1) IOMobileFramebufferRelbufInfo (notification type 7) via native 26C5035r
//    IOMobileFramebufferLegacy::relbufinfo_notify_dispatch(swapID, t1, t2)
// 2) Calibrated 64-frame telescoping VBlank PeriodEstimator + TimedPresent
//    anti-2-frame-latchup pacing (adapted from ios-on-switch-lmao SwitchTimedPresent.h)
//    using the 26C5035r IOMFBSwapIORequest offsets (+1072 requested, +1080 accepted).

extern "C" IOReturn native_legacy_relbuf_notify(void *display, uint32_t swapID, uint64_t time1, uint64_t time2);
extern "C" uint64_t opd2404_display_pacing[12];
extern "C" int opd2404_timed_present_mode;
extern "C" int opd2404_relbuf_notify_mode;

namespace pad_timed_present {

struct Clock {
    uint64_t nowAbsolute, nowContinuous;
    uint64_t lastFrameEnd;
    uint64_t period;
    uint64_t horizon;
    uint64_t accepted;
    bool periodCalibrated;
};

enum class Decision {
    Due,
    Early,
    NeedsPhase,
    OrdinaryUnphased,
    LatchupBroken,
};

static constexpr uint64_t kMaxPhaseAgePeriods = 120;
static constexpr uint64_t kUncalibratedMaxPhaseAgePeriods = 16;
static constexpr unsigned kPeriodSpanFrames = 64;

struct PeriodEstimator {
    uint64_t spanStart;
    uint32_t spanCount;
    uint64_t measured;

    bool observe(uint64_t now, uint64_t last, uint64_t nominal)
    {
        if (!last || now <= last || !nominal) {
            spanStart = now;
            spanCount = 0;
            return false;
        }
        const uint64_t delta = now - last;
        if (delta < nominal - nominal / 8 || delta > nominal + nominal / 8) {
            spanStart = now;
            spanCount = 0;
            return false;
        }
        if (spanCount == 0) {
            spanStart = last;
            spanCount = 1;
            return false;
        }
        if (++spanCount < kPeriodSpanFrames)
            return false;
        const uint64_t spanAvg = (now - spanStart + spanCount / 2) / spanCount;
        measured = measured ? (measured * 3 + spanAvg + 2) / 4 : spanAvg;
        spanStart = now;
        spanCount = 0;
        return true;
    }
};

static inline Decision decide(uint64_t requestedContinuous, const Clock &c)
{
    if (!requestedContinuous || !c.period || c.nowContinuous < c.nowAbsolute)
        return Decision::Due;
    const uint64_t asleep = c.nowContinuous - c.nowAbsolute;
    if (requestedContinuous <= asleep)
        return Decision::Due;
    const uint64_t requested = requestedContinuous - asleep;
    if (requested <= c.nowAbsolute + c.period / 2 || requested - c.nowAbsolute > c.horizon)
        return Decision::Due;
    const uint64_t lastFrameEnd = c.lastFrameEnd > c.nowAbsolute ? c.nowAbsolute : c.lastFrameEnd;
    const uint64_t span = c.period + c.period / 16;
    const bool ordinary = c.accepted && requested <= c.accepted + span;
    const uint64_t maxAge = c.periodCalibrated ? kMaxPhaseAgePeriods : kUncalibratedMaxPhaseAgePeriods;
    const uint64_t elapsed = lastFrameEnd ? c.nowAbsolute - lastFrameEnd : 0;
    const uint64_t agePeriods = elapsed / c.period;
    if (!lastFrameEnd || agePeriods >= maxAge)
        return ordinary ? Decision::OrdinaryUnphased : Decision::NeedsPhase;
    uint64_t nextFrameEnd = lastFrameEnd + c.period;
    if (agePeriods > 0) {
        const uint64_t nearest = lastFrameEnd + ((elapsed + c.period / 2) / c.period) * c.period;
        const uint64_t dist = nearest > c.nowAbsolute ? nearest - c.nowAbsolute : c.nowAbsolute - nearest;
        const uint64_t uncertainty = agePeriods * (c.periodCalibrated ? (c.period / 4096) : (c.period / 512));
        if (dist <= uncertainty)
            return ordinary ? Decision::OrdinaryUnphased : Decision::NeedsPhase;
        nextFrameEnd = nearest > c.nowAbsolute ? nearest : nearest + c.period;
    }
    if (requested <= nextFrameEnd + c.period / 2)
        return Decision::Due;
    // Break Darwin 26/27 IOMFBDisplay 2-frame latch-up: when free_pages == 1,
    // WindowServer stamps F(k+2) - 0.125*P (nextFrameEnd + 0.875*P). Holding that
    // stamp keeps two pages occupied indefinitely; release it immediately while
    // still honoring explicit presentAtTime:/CAMetalDisplayLink targets >= nextFrameEnd + P.
    if (requested > nextFrameEnd + (c.period * 3) / 4 &&
        requested < nextFrameEnd + c.period - c.period / 16)
        return Decision::LatchupBroken;
    return Decision::Early;
}

} // namespace pad_timed_present
