// SPDX-License-Identifier: BSD-2-Clause-Patent
// Optional boot trace in the diagnostic Boot image's reserved tail.
#include <stdarg.h>
#include <arm/pmap_public.h>
#include <kern/backtrace.h>
#include <sys/msgbuf.h>
#include "PadGunyahWatchdog.h"
#include "PadQualcommScm.h"
#include "PadA750Progress.h"

extern "C" struct msgbuf *msgbufp;
extern "C" volatile uint32_t native_legacy_stage __attribute__((weak_import));
extern "C" volatile uint32_t native_legacy_frame_count __attribute__((weak_import));
extern "C" volatile uint32_t native_legacy_retirement_calls __attribute__((weak_import));
extern "C" volatile uint64_t native_legacy_copy_n __attribute__((weak_import));
extern "C" volatile uint64_t native_legacy_copy_last __attribute__((weak_import));
extern "C" volatile uint32_t native_legacy_formats[10] __attribute__((weak_import));
extern "C" volatile int native_legacy_client_pid __attribute__((weak_import));
extern "C" volatile uint32_t native_legacy_swap_validation_calls __attribute__((weak_import));
extern "C" volatile uint32_t native_legacy_swap_validation_reason __attribute__((weak_import));
extern "C" volatile uint32_t native_legacy_prepare_calls __attribute__((weak_import));
extern "C" volatile uint32_t native_legacy_transfer_calls __attribute__((weak_import));
extern "C" volatile int native_legacy_transfer_status __attribute__((weak_import));
extern "C" int opd2404_timesync_interface_state __attribute__((weak_import));
extern "C" volatile uint32_t armcpu_core_timer[8], armcpu_core_sgi[8];
extern "C" volatile uint32_t armcpu_gic_boot[8], armcpu_smp_running, armcpu_smp_requested;
extern "C" volatile uint32_t armcpu_pad_spi_ipi_config;
extern "C" volatile uint32_t armcpu_smp_step[8], armcpu_smp_fail[8];
extern "C" volatile uint32_t armcpu_cpu_init_completed;
extern "C" bool sched_is_cpu_init_completed(void);
extern "C" volatile int32_t armcpu_smp_psci_rc[8];
extern "C" volatile uint64_t armcpu_ipi_sent;
extern "C" uint32_t ml_outside_memory_pages, ml_outside_memory_refused, processor_avail_count;
extern "C" uint32_t processor_avail_count_user;
extern "C" bool arm_vm_outside_range(unsigned int, pmap_paddr_t *, pmap_paddr_t *);
extern "C" unsigned int real_ncpus;
extern "C" uint64_t opd2404_shared_va_size();
extern "C" int desiredvnodes;
extern "C" long numvnodes, freevnodes, deadvnodes;
extern "C" int opd2404_watchdog_service_state;
extern "C" int opd2404_watchdog_boot_stage;
extern "C" uint64_t opd2404_watchdog_last_extend_tick;
extern "C" uint32_t opd2404_watchdog_extend_count;
extern "C" uint32_t opd2404_watchdog_disable_count;
extern "C" void opd2404_start_watchdog_service();
extern "C" volatile int opd2404_watchdog_force_freeze = 0;
extern "C" volatile uint32_t armcpu_wdt_armed __attribute__((weak_import));
extern "C" volatile uint32_t armcpu_wdt_cpu0_check __attribute__((weak_import));
extern "C" volatile uint32_t armcpu_wdt_freq __attribute__((weak_import));
extern "C" volatile uint32_t armcpu_wdt_reset_started __attribute__((weak_import));
extern "C" volatile uint64_t armcpu_wdt_last_pet_cnt __attribute__((weak_import));
extern "C" volatile uint64_t armcpu_wdt_arm_deadline __attribute__((weak_import));
extern "C" volatile uint64_t armcpu_wdt_panic_cnt __attribute__((weak_import));
extern "C" volatile uint64_t armcpu_wdt_gpu_reset_cnt __attribute__((weak_import));
extern "C" volatile uint64_t armcpu_wdt_cpu0_cnt __attribute__((weak_import));
extern "C" volatile uint64_t armcpu_wdt_core_cnt[8] __attribute__((weak_import));
extern "C" IOReturn armcpu_spi_set_1ofn(uint32_t, uint64_t *) __attribute__((weak_import));
extern "C" IOReturn armcpu_spi_route_core(uint32_t, uint32_t, uint8_t, uint64_t *, uint32_t *) __attribute__((weak_import));
extern "C" void armcpu_wdt_ping_core(uint32_t) __attribute__((weak_import));
extern "C" void __attribute__((noreturn)) armcpu_emergency_reset(uint32_t eoiIntId, bool hasEoi) __attribute__((weak_import));
static uint64_t padWatchdogArmDeadline = 0;
static uint32_t padWatchdogGpuStallTicks = 0;
static uint32_t padWatchdogGpuLockTicks = 0;
static uint32_t padWatchdogGpuLastDone = 0;
static uint32_t padWatchdogGpuLastSub = 0;
extern "C" volatile uint64_t opd2404_dpu_stuck_since_cnt __attribute__((weak_import));
extern "C" volatile uint32_t opd2404_dpu_unrecovered_fail __attribute__((weak_import));
extern "C" bool opd2404_gop_asleep(void) __attribute__((weak_import));
extern "C" PadA750Progress opd2404_gpu_progress __attribute__((weak_import));
static uint32_t padWatchdogGpuProgress, padWatchdogGpuBusySamples;
static uint32_t padWatchdogBarkAttached = 0;
static uint32_t padWatchdogBarkCore = 0;
static uint64_t padWatchdogBarkRouter = 0;
static uint32_t padWatchdogTcsrBefore = 0xffffffffu;
static uint32_t padWatchdogTcsrAfter = 0xffffffffu;
static int32_t padWatchdogTcsrRc = -1;
static int32_t padWatchdogScmDloadRc = -1;
static int32_t padWatchdogSdiRc = -1;
static uint64_t padWatchdogSdiRes = 0;
static uint64_t padWatchdogSdiFn = 0;
static uint32_t padWatchdogImemBefore = 0xffffffffu;
static uint32_t padWatchdogImemAfter = 0xffffffffu;
static unsigned padWatchdogThreadsStarted = 0;

// Layer 0: External PMK8550 PMIC Hardware Watchdog (SID 0, pon_pbs@800, PPID 0x008)
// over SPMI PMIC Arbiter v7. Runs in independent PMIC silicon clocked by its own
// 32 kHz sleep crystal; physically HARD_RESETs all SoC rails on expiry even if all
// 8 CPUs, Gunyah EL2, QSEE/TZ EL3, SDI, SMMU, or GPU/NoC buses are deadlocked.
static IOMemoryMap *gPmicWdtObsMap = nullptr;
static IOMemoryMap *gPmicWdtChnMap = nullptr;
static volatile uint32_t *gPmicWdtObsCh = nullptr;
static volatile uint32_t *gPmicWdtChnCh = nullptr;
static volatile uint32_t gPmicWdtSpmiLock = 0;
static volatile int32_t gPmicWdtStage = 0; // 1 = ready & verified, <0 = init error
static int32_t gPmicWdtApid = -1;
static int32_t gPmicWdtOwner = -1;
static uint8_t gPmicWdtType = 0;
static uint8_t gPmicWdtSubtype = 0;
static uint8_t gPmicWdtInitS1 = 0;
static uint8_t gPmicWdtInitS2 = 0;
static uint8_t gPmicWdtInitCtl = 0;
static uint8_t gPmicWdtInitEn = 0;
static uint8_t gPmicWdtCurS1 = 0;
static uint8_t gPmicWdtCurS2 = 0;
static uint8_t gPmicWdtCurCtl = 0;
static uint8_t gPmicWdtCurEn = 0;
static uint8_t gPmicWdtInitIntEn = 0;
static uint8_t gPmicWdtInitPsHoldCtl = 0;
static uint8_t gPmicWdtInitPsHoldEn = 0;
static uint8_t gPmicWdtCurIntEn = 0;
static uint8_t gPmicWdtCurRtSts = 0;
static uint8_t gPmicWdtCurLatSts = 0;
static uint8_t gPmicWdtCurPsHoldCtl = 0;
static uint8_t gPmicWdtCurPsHoldEn = 0;
static volatile uint64_t gPmicWdtPausePetUntil = 0;
static volatile uint32_t gPmicWdtRestoreDefault = 0;
static volatile uint32_t gPmicWdtPets = 0;
static volatile uint32_t gPmicWdtErrors = 0;

static constexpr uint32_t kPmicPonPbsPpid     = 0x008u; // PMK8550 SID 0, base 0x0800
static constexpr uint8_t  kPmicRegPerphType   = 0x04u;
static constexpr uint8_t  kPmicRegPerphSub    = 0x05u;
static constexpr uint8_t  kPmicRegIntRtSts    = 0x10u;
static constexpr uint8_t  kPmicRegIntSetType  = 0x11u;
static constexpr uint8_t  kPmicRegIntPolHi    = 0x12u;
static constexpr uint8_t  kPmicRegIntPolLo    = 0x13u;
static constexpr uint8_t  kPmicRegIntLatClr   = 0x14u; // W1C
static constexpr uint8_t  kPmicRegIntEnSet    = 0x15u; // W1S (read = INT_EN_STS); never RMW W1C 0x16!
static constexpr uint8_t  kPmicRegIntLatSts   = 0x18u;
static constexpr uint8_t  kPmicRegWdS1Timer   = 0x4cu; // PON Gen3 WD_RESET_S1_TIMER (bits 6:0, seconds)
static constexpr uint8_t  kPmicRegWdS2Timer   = 0x4du; // PON Gen3 WD_RESET_S2_TIMER (bits 6:0, seconds)
static constexpr uint8_t  kPmicRegWdS2Ctl     = 0x4eu; // PON Gen3 WD_RESET_S2_CTL (bits 3:0, 7=HARD_RESET)
static constexpr uint8_t  kPmicRegWdS2Ctl2    = 0x4fu; // PON Gen3 WD_RESET_S2_CTL2 (bit 7=ENABLE)
static constexpr uint8_t  kPmicRegWdPet       = 0x50u; // PON Gen3 WD_RESET_PET (bit 0=PET, WO)
static constexpr uint8_t  kPmicRegPsHoldCtl   = 0x52u; // PON Gen3 PS_HOLD_RST_CTL (bits 3:0)
static constexpr uint8_t  kPmicRegPsHoldCtl2  = 0x53u; // PON Gen3 PS_HOLD_RST_CTL2 (bit 7=ENABLE)
static constexpr uint8_t  kPmicRegSwRstCtl    = 0x62u; // PON Gen3 SW_RST_S2_CTL (bits 3:0)
static constexpr uint8_t  kPmicRegSwRstCtl2   = 0x63u; // PON Gen3 SW_RST_S2_CTL2 (bit 7=ENABLE)
static constexpr uint8_t  kPmicRegSwRstGo     = 0x64u; // PON Gen3 SW_RST_GO (write 0xA5 to execute)
static constexpr uint8_t  kPmicResetShutdown  = 0x04u; // PON_POWER_OFF_TYPE_SHUTDOWN
static constexpr uint8_t  kPmicWdResetHard    = 0x07u; // PON_POWER_OFF_TYPE_HARD_RESET
static constexpr uint8_t  kPmicWdDefaultSec   = 40u;

// Pure cntvct_el0 busy-wait usable with IRQs disabled and in panic/FIQ context.
// Required by Qualcomm PMK8550 PON Gen3 hardware: >= 10 sleep clock cycles (32.768 kHz,
// ~305 us; stock qpnp-power-on.c uses udelay(500); we use 1000 us for safety margin).
static void padPmicDelayUs(uint64_t us)
{
    const uint64_t freq = PadGunyahWatchdog::frequency();
    if (!freq) {
        for (uint64_t i = 0; i < us * 20ULL; ++i) {
            __asm__ volatile("yield" ::: "memory");
        }
        return;
    }
    const uint64_t ticks = (freq * us + 999999ULL) / 1000000ULL;
    const uint64_t start = PadGunyahWatchdog::counter();
    while ((PadGunyahWatchdog::counter() - start) < ticks) {
        __asm__ volatile("yield" ::: "memory");
    }
}

static bool padPmicSpmiWait(volatile uint32_t *ch)
{
    const uint64_t freq = PadGunyahWatchdog::frequency();
    const uint64_t start = PadGunyahWatchdog::counter();
    const uint64_t limit = freq ? (freq / 200ULL) : 0ULL; // 5 ms
    for (unsigned i = 0; i < 200000u; ++i) {
        const uint32_t st = ch[2];
        if (st & 1u) {
            return (st & 0xeu) == 0u;
        }
        if (limit && (PadGunyahWatchdog::counter() - start) >= limit) {
            break;
        }
        __asm__ volatile("yield" ::: "memory");
    }
    return false;
}

static bool padPmicSpmiRead8Raw(uint8_t reg, uint8_t *out)
{
    volatile uint32_t *ch = __atomic_load_n(&gPmicWdtObsCh, __ATOMIC_ACQUIRE);
    if (!ch || !out) return false;
    ch[0] = (1u << 27) | (uint32_t(reg) << 4); // BR_OP_EXT_READL, bc=0 (1 byte)
    __asm__ volatile("dsb sy" ::: "memory");
    if (!padPmicSpmiWait(ch)) return false;
    *out = static_cast<uint8_t>(ch[6]);
    return true;
}

static bool padPmicSpmiWrite8Raw(uint8_t reg, uint8_t val)
{
    volatile uint32_t *ch = __atomic_load_n(&gPmicWdtChnCh, __ATOMIC_ACQUIRE);
    if (!ch) return false;
    ch[4] = val;
    __asm__ volatile("dsb sy" ::: "memory");
    ch[0] = (0u << 27) | (uint32_t(reg) << 4); // BR_OP_EXT_WRITEL, bc=0 (1 byte)
    __asm__ volatile("dsb sy" ::: "memory");
    return padPmicSpmiWait(ch);
}

static bool padPmicSpmiUpdateBitsRaw(uint8_t reg, uint8_t mask, uint8_t val)
{
    uint8_t cur = 0;
    if (!padPmicSpmiRead8Raw(reg, &cur)) return false;
    const uint8_t next = static_cast<uint8_t>((cur & ~mask) | (val & mask));
    return padPmicSpmiWrite8Raw(reg, next);
}

static bool padPmicSpmiAcquire(bool emergency)
{
    const uint64_t freq = PadGunyahWatchdog::frequency();
    const uint64_t start = PadGunyahWatchdog::counter();
    const uint64_t limit = freq ? (freq / (emergency ? 200ULL : 100ULL)) : 0ULL; // 5ms emergency / 10ms normal
    for (unsigned i = 0; i < 200000u; ++i) {
        if (__atomic_exchange_n(&gPmicWdtSpmiLock, 1u, __ATOMIC_ACQUIRE) == 0u) {
            return true;
        }
        if (limit && (PadGunyahWatchdog::counter() - start) >= limit) {
            break;
        }
        __asm__ volatile("yield" ::: "memory");
    }
    return false;
}

static void padPmicSpmiRelease()
{
    __atomic_store_n(&gPmicWdtSpmiLock, 0u, __ATOMIC_RELEASE);
}

static void padPmicReadStateRaw()
{
    (void)padPmicSpmiRead8Raw(kPmicRegWdS1Timer, &gPmicWdtCurS1);
    (void)padPmicSpmiRead8Raw(kPmicRegWdS2Timer, &gPmicWdtCurS2);
    (void)padPmicSpmiRead8Raw(kPmicRegWdS2Ctl, &gPmicWdtCurCtl);
    (void)padPmicSpmiRead8Raw(kPmicRegWdS2Ctl2, &gPmicWdtCurEn);
    (void)padPmicSpmiRead8Raw(kPmicRegIntEnSet, &gPmicWdtCurIntEn);
    (void)padPmicSpmiRead8Raw(kPmicRegIntRtSts, &gPmicWdtCurRtSts);
    (void)padPmicSpmiRead8Raw(kPmicRegIntLatSts, &gPmicWdtCurLatSts);
    (void)padPmicSpmiRead8Raw(kPmicRegPsHoldCtl, &gPmicWdtCurPsHoldCtl);
    (void)padPmicSpmiRead8Raw(kPmicRegPsHoldCtl2, &gPmicWdtCurPsHoldEn);
}

static bool padPmicSetPsHoldTypeRaw(uint8_t resetType)
{
    // Match stock qpnp-power-on.c qpnp_pon_reset_config() on PMK8550 PON Gen3:
    // disable CTL2 (0x53) -> wait >= 10 sleep clk cycles -> set CTL (0x52) -> enable CTL2 (0x53).
    bool ok = padPmicSpmiUpdateBitsRaw(kPmicRegPsHoldCtl2, 0x80u, 0x00u);
    padPmicDelayUs(1000ULL);
    ok = padPmicSpmiUpdateBitsRaw(kPmicRegPsHoldCtl, 0x0fu, resetType & 0x0fu) && ok;
    ok = padPmicSpmiUpdateBitsRaw(kPmicRegPsHoldCtl2, 0x80u, 0x80u) && ok;
    padPmicDelayUs(1000ULL);
    return ok;
}

static bool padPmicWdtProgramSplitRaw(uint8_t s1, uint8_t s2, uint8_t rstype, bool enable)
{
    if (s1 > 127u) s1 = 127u;
    if (s2 > 127u) s2 = 127u;
    // Match Qualcomm PMK8550 PON Gen3 32.768 kHz sleep-clock domain synchronization:
    // disable EN -> wait 1 ms (>= 32 sleep clk cycles) -> program S2/S1/CTL ->
    // clear latched WD bark -> enable EN -> wait 1 ms -> direct PET write.
    bool ok = padPmicSpmiUpdateBitsRaw(kPmicRegWdS2Ctl2, 0x80u, 0x00u);
    padPmicDelayUs(1000ULL);
    ok = padPmicSpmiUpdateBitsRaw(kPmicRegWdS2Timer, 0x7fu, s2) && ok;
    ok = padPmicSpmiUpdateBitsRaw(kPmicRegWdS1Timer, 0x7fu, s1) && ok;
    ok = padPmicSpmiUpdateBitsRaw(kPmicRegWdS2Ctl, 0x0fu, rstype & 0x0fu) && ok;
    (void)padPmicSpmiWrite8Raw(kPmicRegIntLatClr, 0x08u);
    if (enable) {
        ok = padPmicSpmiUpdateBitsRaw(kPmicRegWdS2Ctl2, 0x80u, 0x80u) && ok;
        padPmicDelayUs(1000ULL);
        ok = padPmicSpmiWrite8Raw(kPmicRegWdPet, 0x01u) && ok;
    }
    padPmicReadStateRaw();
    return ok;
}

static bool padPmicWdtProgramRaw(uint8_t seconds, uint8_t rstype, bool enable)
{
    // Always keep BOTH S1 >= 1 and S2 >= 1 so PMK8550 PON Gen3 transitions cleanly
    // through Stage 1 (bark / RT_STS bit 3) into Stage 2 (HARD_RESET).
    uint8_t s1, s2;
    if (seconds < 2u) {
        s1 = 1u;
        s2 = 1u;
    } else {
        s1 = static_cast<uint8_t>(seconds / 2u);
        s2 = static_cast<uint8_t>(seconds - s1);
        if (s1 > 127u) s1 = 127u;
        if (s2 > 127u) s2 = 127u;
    }
    return padPmicWdtProgramSplitRaw(s1, s2, rstype, enable);
}

static void padPmicWdtInit(uint8_t timeoutSec)
{
    auto coreMap = padMapA750Mmio(0x0c400000ULL, 0x3000u, false);
    auto cnfgMap = padMapA750Mmio(0x0c42d000ULL, 0x4000u, false);
    if (!coreMap || !cnfgMap) {
        __atomic_store_n(&gPmicWdtStage, -1, __ATOMIC_RELEASE);
        return;
    }
    const volatile uint32_t *core = reinterpret_cast<const volatile uint32_t *>(coreMap->getVirtualAddress());
    const volatile uint32_t *cnfg = reinterpret_cast<const volatile uint32_t *>(cnfgMap->getVirtualAddress());
    const uint32_t version = core[0];
    const uint32_t count = core[1] & 0x7ffu;
    if (version < 0x70000000u || version >= 0x80000000u || !count || count > 1024u) {
        __atomic_store_n(&gPmicWdtStage, -2, __ATOMIC_RELEASE);
        return;
    }
    int bestApid = -1;
    int bestOwner = -1;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t map = core[(0x2000u + 4u * i) / 4u];
        if (!map || ((map >> 8) & 0xfffu) != kPmicPonPbsPpid) continue;
        const int owner = static_cast<int>(cnfg[i] & 7u);
        if (bestApid < 0 || owner == 0) {
            bestApid = static_cast<int>(i);
            bestOwner = owner;
        }
    }
    gPmicWdtApid = bestApid;
    gPmicWdtOwner = bestOwner;
    if (bestApid < 0 || bestOwner != 0) {
        __atomic_store_n(&gPmicWdtStage, bestApid < 0 ? -3 : -4, __ATOMIC_RELEASE);
        return;
    }
    const uint64_t obsPa = 0x0c440000ULL + 0x20ULL * static_cast<uint32_t>(bestApid);
    const uint64_t obsBase = obsPa & ~0xfffULL;
    const uint32_t obsOff = static_cast<uint32_t>(obsPa - obsBase);
    const uint64_t chnPa = 0x0c500000ULL + 0x1000ULL * static_cast<uint32_t>(bestApid);
    IODeviceMemory *obsMem = IODeviceMemory::withRange(obsBase, 0x1000ULL);
    IODeviceMemory *chnMem = IODeviceMemory::withRange(chnPa, 0x1000ULL);
    if (!obsMem || !chnMem) {
        if (obsMem) obsMem->release();
        if (chnMem) chnMem->release();
        __atomic_store_n(&gPmicWdtStage, -5, __ATOMIC_RELEASE);
        return;
    }
    IOMemoryMap *obsMap = obsMem->map(kIOMapAnywhere | kIOMapInhibitCache);
    IOMemoryMap *chnMap = chnMem->map(kIOMapAnywhere | kIOMapInhibitCache);
    obsMem->release();
    chnMem->release();
    if (!obsMap || !chnMap) {
        if (obsMap) obsMap->release();
        if (chnMap) chnMap->release();
        __atomic_store_n(&gPmicWdtStage, -6, __ATOMIC_RELEASE);
        return;
    }
    gPmicWdtObsMap = obsMap;
    gPmicWdtChnMap = chnMap;
    __atomic_store_n(&gPmicWdtObsCh,
        reinterpret_cast<volatile uint32_t *>(obsMap->getVirtualAddress() + obsOff), __ATOMIC_RELEASE);
    __atomic_store_n(&gPmicWdtChnCh,
        reinterpret_cast<volatile uint32_t *>(chnMap->getVirtualAddress()), __ATOMIC_RELEASE);

    if (!padPmicSpmiAcquire(false)) {
        __atomic_store_n(&gPmicWdtStage, -7, __ATOMIC_RELEASE);
        return;
    }
    uint8_t ptype = 0, psub = 0;
    const bool idOk = padPmicSpmiRead8Raw(kPmicRegPerphType, &ptype) &&
                      padPmicSpmiRead8Raw(kPmicRegPerphSub, &psub);
    gPmicWdtType = ptype;
    gPmicWdtSubtype = psub;
    if (!idOk || ptype != 0x01u || (psub & 0xfeu) != 0x08u) {
        padPmicSpmiRelease();
        __atomic_store_n(&gPmicWdtStage, -8, __ATOMIC_RELEASE);
        return;
    }
    (void)padPmicSpmiRead8Raw(kPmicRegWdS1Timer, &gPmicWdtInitS1);
    (void)padPmicSpmiRead8Raw(kPmicRegWdS2Timer, &gPmicWdtInitS2);
    (void)padPmicSpmiRead8Raw(kPmicRegWdS2Ctl, &gPmicWdtInitCtl);
    (void)padPmicSpmiRead8Raw(kPmicRegWdS2Ctl2, &gPmicWdtInitEn);
    (void)padPmicSpmiRead8Raw(kPmicRegIntEnSet, &gPmicWdtInitIntEn);
    (void)padPmicSpmiRead8Raw(kPmicRegPsHoldCtl, &gPmicWdtInitPsHoldCtl);
    (void)padPmicSpmiRead8Raw(kPmicRegPsHoldCtl2, &gPmicWdtInitPsHoldEn);
    // Match live OPD2404 Android PON_PBS interrupt configuration (0x15=0xbf, bit 3 ENABLED):
    // PON_PBS routes triggers internally to PBS (NOT HLOS). Never RMW W1C register 0x16
    // (INT_EN_CLR) because reading 0x16 returns INT_EN_STS and writing it back clears all bits!
    (void)padPmicSpmiUpdateBitsRaw(kPmicRegIntSetType, 0x08u, 0x00u);
    (void)padPmicSpmiUpdateBitsRaw(kPmicRegIntPolHi,   0x08u, 0x08u);
    (void)padPmicSpmiUpdateBitsRaw(kPmicRegIntPolLo,   0x08u, 0x00u);
    (void)padPmicSpmiWrite8Raw(kPmicRegIntLatClr, 0x08u);
    (void)padPmicSpmiWrite8Raw(kPmicRegIntEnSet,  0x08u);
    // Configure PS_HOLD_RST_CTL (0x52) = HARD_RESET (0x07) instead of WARM_RESET (0x01)
    // so every PSCI_SYSTEM_RESET / Gunyah WDT bite performs a clean hardware rail reset
    // rather than entering warm-reset SDI/ramdump paths.
    (void)padPmicSetPsHoldTypeRaw(kPmicWdResetHard);

    const uint8_t wantS1 = static_cast<uint8_t>(timeoutSec / 2u);
    const uint8_t wantS2 = static_cast<uint8_t>(timeoutSec - wantS1);
    const bool progOk = padPmicWdtProgramSplitRaw(wantS1, wantS2, kPmicWdResetHard, true);
    padPmicSpmiRelease();
    if (!progOk || (gPmicWdtCurS1 & 0x7fu) != wantS1 || (gPmicWdtCurS2 & 0x7fu) != wantS2 ||
        (gPmicWdtCurCtl & 0x0fu) != kPmicWdResetHard || (gPmicWdtCurEn & 0x80u) != 0x80u) {
        __atomic_store_n(&gPmicWdtStage, -9, __ATOMIC_RELEASE);
        return;
    }
    __atomic_add_fetch(&gPmicWdtPets, 1u, __ATOMIC_RELAXED);
    __atomic_store_n(&gPmicWdtStage, 1, __ATOMIC_RELEASE);
}

static bool padPmicWdtPet()
{
    if (__atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE) != 1) return false;
    if (!padPmicSpmiAcquire(false)) {
        __atomic_add_fetch(&gPmicWdtErrors, 1u, __ATOMIC_RELAXED);
        return false;
    }
    const bool ok = padPmicSpmiWrite8Raw(kPmicRegWdPet, 0x01u);
    padPmicSpmiRelease();
    if (ok) {
        __atomic_add_fetch(&gPmicWdtPets, 1u, __ATOMIC_RELAXED);
    } else {
        __atomic_add_fetch(&gPmicWdtErrors, 1u, __ATOMIC_RELAXED);
    }
    return ok;
}

extern "C" void opd2404_pmic_wdt_arm_emergency(uint8_t seconds)
{
    if (__atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE) != 1) return;
    if (seconds < 2u) seconds = 2u;
    const bool locked = padPmicSpmiAcquire(true);
    (void)padPmicSetPsHoldTypeRaw(kPmicWdResetHard);
    (void)padPmicWdtProgramRaw(seconds, kPmicWdResetHard, true);
    if (locked) padPmicSpmiRelease();
}

extern "C" void opd2404_pmic_sw_hard_reset(void)
{
    if (__atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE) != 1) return;
    const bool locked = padPmicSpmiAcquire(true);
    // Match stock qpnp-power-on.c qpnp_pon_modem_pwr_off() SW_RST_GO sequence (0x62..0x64).
    (void)padPmicSpmiWrite8Raw(kPmicRegSwRstCtl2, 0x00u);
    padPmicDelayUs(1000ULL);
    (void)padPmicSpmiWrite8Raw(kPmicRegSwRstCtl, kPmicWdResetHard);
    (void)padPmicSpmiWrite8Raw(kPmicRegSwRstCtl2, 0x80u);
    padPmicDelayUs(1000ULL);
    (void)padPmicSpmiWrite8Raw(kPmicRegSwRstGo, 0xa5u);
    if (locked) padPmicSpmiRelease();
}

extern "C" void opd2404_pmic_wdt_disable(void)
{
    if (__atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE) != 1) return;
    const bool locked = padPmicSpmiAcquire(true);
    (void)padPmicSpmiWrite8Raw(kPmicRegWdPet, 0x01u);
    (void)padPmicSpmiUpdateBitsRaw(kPmicRegWdS2Ctl2, 0x80u, 0x00u);
    padPmicDelayUs(1000ULL);
    // Configure PS_HOLD for clean SHUTDOWN before PSCI_SYSTEM_OFF.
    (void)padPmicSetPsHoldTypeRaw(kPmicResetShutdown);
    padPmicReadStateRaw();
    if (locked) padPmicSpmiRelease();
}

extern "C" void opd2404_sdi_disable_atomic(void)
{
    // STRICTLY atomic FAST_CALL SMC matching stock qcom_scm_disable_sdi() ->
    // qcom_scm_call_atomic() (0xc2000109 = FAST_CALL | SMC_64 | SIP | 0x0109).
    // NEVER issue a STD_CALL (bit 31 == 0, e.g. 0x42000109) with IRQs masked,
    // as TZ WAITQ/mutex calls hang EL3 and freeze the SoC!
    uint64_t next = __atomic_load_n(&padWatchdogSdiFn, __ATOMIC_ACQUIRE);
    if (!next || (next & (1ULL << 31)) == 0ULL) {
        return;
    }
    uint64_t cookie = 0;
    for (unsigned attempt = 0; attempt < 8u; ++attempt) {
        register uint64_t x0 __asm__("x0") = next;
        register uint64_t x1 __asm__("x1") = 2ULL;
        register uint64_t x2 __asm__("x2") = 1ULL;
        register uint64_t x3 __asm__("x3") = 0ULL;
        register uint64_t x4 __asm__("x4") = 0ULL;
        register uint64_t x5 __asm__("x5") = 0ULL;
        register uint64_t x6 __asm__("x6") = cookie;
        register uint64_t x7 __asm__("x7") = 0ULL;
        __asm__ volatile("dsb sy\n\tsmc #0"
            : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
            :: "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "cc", "memory");
        if (static_cast<int64_t>(x0) == 1) {
            next = 1ULL;
            cookie = x6;
        } else {
            break;
        }
    }
}

static void __attribute__((noreturn)) padSafeEmergencyReset(uint32_t eoiIntId, bool hasEoi)
{
    if (&armcpu_emergency_reset) {
        armcpu_emergency_reset(eoiIntId, hasEoi);
    }
    if (hasEoi) {
        const uint64_t id = eoiIntId;
        __asm__ volatile("msr icc_eoir1_el1, %0\n\tisb" :: "r"(id) : "memory");
    }
    __asm__ volatile("msr daifset, #0xf\n\tisb" ::: "memory");
    opd2404_pmic_wdt_arm_emergency(4u);
    opd2404_sdi_disable_atomic();
    __asm__ volatile("dsb sy" ::: "memory");
    (void)PadGunyahWatchdog::call(0x84000009);
    opd2404_pmic_wdt_arm_emergency(2u);
    opd2404_pmic_sw_hard_reset();
    for (;;) {
        __asm__ volatile("wfe" ::: "memory");
    }
}

static void padWatchdogBarkIrq(void *)
{
    // Gunyah watchdog 28s Bark hardware IRQ (GIC SPI 0 = INTID 32).
    // Route through the unified single-CPU EOI + 4s PMIC hard-reset + SDI-disable + PSCI path.
    padSafeEmergencyReset(32u, true);
}
extern "C" void opd2404_display_wait_snapshot(bool);
extern "C" bool opd2404_desktop_processes_running();
extern "C" unsigned opd2404_copy_display_wait_samples(char *, size_t);
extern "C" unsigned opd2404_framebuffer_mode_report(char *, size_t) __attribute__((weak_import));
extern "C" unsigned opd2404_display_power_report(char *, size_t) __attribute__((weak_import));
extern "C" int opd2404_capture_console_state(uint32_t *) __attribute__((weak_import));
extern "C" uint32_t opd2404_pack_workers[2] __attribute__((weak_import));
extern "C" bool opd2404_capture_scanout(uint16_t *, size_t, uint16_t, uint16_t *, uint32_t *) __attribute__((weak_import));
extern "C" uint32_t opd2404_panel_mode[4] __attribute__((weak_import));
extern "C" uint32_t opd2404_flip_stats[5] __attribute__((weak_import));
extern "C" uint32_t opd2404_gpu_fence_wakeups[2] __attribute__((weak_import));
extern "C" uint32_t opd2404_gpu_fence_snapshots __attribute__((weak_import));
extern "C" uint64_t opd2404_fence_dispatch[3] __attribute__((weak_import));
extern "C" uint32_t opd2404_fence_gate[2] __attribute__((weak_import));
extern "C" uint32_t opd2404_scanout_clean_frames[3] __attribute__((weak_import));
extern "C" uint64_t opd2404_swap_queue[5] __attribute__((weak_import));
extern "C" uint64_t opd2404_swap_history_skipped __attribute__((weak_import));
extern "C" uint64_t opd2404_committed_swaps[3] __attribute__((weak_import));
extern "C" volatile uint32_t native_legacy_ring_cap __attribute__((weak_import));
extern "C" uint64_t opd2404_cache_ranges[4] __attribute__((weak_import));
extern "C" uint64_t opd2404_read_worker[2] __attribute__((weak_import));
extern "C" uint32_t opd2404_direct_latches __attribute__((weak_import));
extern "C" uint32_t opd2404_display_cadence[11] __attribute__((weak_import));
extern "C" unsigned opd2404_display_queue_events[3] __attribute__((weak_import));
extern "C" uint64_t opd2404_present_us[2] __attribute__((weak_import));
extern "C" uint64_t opd2404_scanout_clean_bytes __attribute__((weak_import));
extern "C" uint32_t opd2404_dpu_interrupts[5] __attribute__((weak_import));
extern "C" uint32_t opd2404_vblank_stats[6] __attribute__((weak_import));
extern "C" volatile uint32_t native_legacy_direct[14] __attribute__((weak_import));
extern "C" uint32_t opd2404_source_views[4] __attribute__((weak_import));
extern "C" uint32_t cs_text_fixup_parsed, cs_text_fixup_applied;

#if defined(XNU_PAD_A750_GRAPHICS)
extern "C" volatile uint64_t native_adreno_import_diag[10], native_adreno_maint_kind[8][3];
extern "C" volatile uint32_t native_adreno_bo_memory[8], native_adreno_import_memory[4];
extern "C" volatile uint32_t native_adreno_import_owners[24][4];
extern "C" volatile uint32_t native_adreno_job_time[8];
#ifdef XNU_PAD_A750_SCOPED_IMPORTS
extern "C" uint64_t opd2404_scoped_maintenance[4];
#endif
#ifdef XNU_PAD_A750_BATCH_RETIRE
extern "C" uint64_t opd2404_gpu_retire_groups[2];
#endif
extern "C" volatile uint64_t native_adreno_submit_us[8];
#endif

static constexpr uint32_t kPadTraceBlocks = 256;
static uint64_t padTraceFirst = 0;
static constexpr uint32_t kPadPanicSector = kPadTraceBlocks - 1;
static constexpr uint32_t kPadGpuHangSector = kPadPanicSector - 1;
static constexpr uint32_t kPadFrameFirst = 231;
static constexpr uint32_t kPadDesktopFrameFirst = kPadFrameFirst - (kPadGpuHangSector - kPadFrameFirst);
static constexpr uint32_t kPadDpuSector = kPadDesktopFrameFirst - 1;
static constexpr size_t kPadFrameBlockBytes = 4096 - 48;
static constexpr size_t kPadFrameBufferBytes = (kPadGpuHangSector - kPadFrameFirst) * 4096;
static constexpr size_t kPadFrameCapacity = (kPadGpuHangSector - kPadFrameFirst) * kPadFrameBlockBytes;
static constexpr uint16_t kPadFrameWidth = 256;

struct PadBootTraceSample {
    char magic[8];
    uint64_t token;
    uint32_t sequence;
    uint32_t textBytes;
    uint32_t displayStage;
    uint32_t ufsStep;
    char text[4096 - 32];
};
static_assert(sizeof(PadBootTraceSample) == 4096, "OPD2404 trace must fit one UFS sector");

struct PadBootFrameChunk {
    char magic[8];
    uint64_t token;
    uint32_t generation;
    uint16_t index, count, width, height;
    uint32_t frame;
    uint64_t elapsedMs;
    uint32_t consoleState, presentedAfterUnlock;
    uint8_t pixels[kPadFrameBlockBytes];
};
static_assert(sizeof(PadBootFrameChunk) == 4096, "OPD2404 scanout chunk must fit one UFS sector");

static PadBootTraceSample padPanicSample;
static PadBootTraceSample padGpuHangSample;
static uint64_t padTraceToken;
static unsigned padPanicStarted;
static unsigned padGpuHangTraceCount;
static unsigned padWatchdogRefreshes;
static bool padDesktopKeepalive;
static uint64_t padOutsideEligibleBytes;
#if defined(XNU_PAD_A750_GRAPHICS)
static uint32_t padFenceQueries[4];
#endif

extern "C" int opd2404_frame_fences(uint32_t *issued, uint32_t *complete)
{
#if defined(XNU_PAD_A750_GRAPHICS)
    if (__atomic_load_n(&padA750GraphicsReady, __ATOMIC_ACQUIRE)) {
        uint32_t detail[3] = {};
        const bool valid = native_adreno_fences_detail(issued, complete, detail);
        if (detail[2] < 4) __atomic_add_fetch(&padFenceQueries[detail[2]], 1u, __ATOMIC_RELAXED);
        return valid ? 1 : 0;
    }
#endif
    return -1;
}

extern "C" void opd2404_display_fence_wait()
{
#if defined(XNU_PAD_A750_GRAPHICS)
    padSignalDisplayWait();
#endif
}

struct PadDsiHost {
    uint32_t ready, control, status, fifo, ack, lane, phyError, timeout, clock, misrMode, videoCrc, errorPin, total;
};

struct PadPanelRegisters {
    unsigned phase;
    uint32_t ahb, axi, gdsc, domainState, mdpVersion;
    uint32_t timing[2], firstFrame[2], lastFrame[2], source[2], stride[2];
    uint32_t crcStatus[3], crc[3];
    uint32_t railConfig[4], railIo[4];
    PadDsiHost hosts[2];
    uint32_t hsync[2], period[2], vstart[2], vend[2], fetch[2], config[2];
    uint64_t elapsedTicks;
    unsigned timingReady;
};

static constexpr unsigned kPadPanelSampleCount = 3;
static PadPanelRegisters padPanelRegisters[kPadPanelSampleCount];

#include "PadDpuHandoff.inc"
#include "PadWifiPcie.inc"
#include "PadWifiPower.inc"

// qcom,cpufreq-epss on this board has four adjacent 4 KiB windows.
// Observe the votes left by firmware alongside the actual XO multiplier.
static unsigned padCpuClockReport(char *dest, size_t size)
{
    auto map = padMapA750Mmio(0x17d91000, 0x4000);
    if (!map) return 0;
    uint32_t current[4]{}, vote[4]{};
    for (unsigned d = 0; d < 4; ++d) {
        const uintptr_t base = map->getVirtualAddress() + d * 0x1000;
        const uint32_t enable = read32(base, 0);
        if (enable == UINT32_MAX || !(enable & 1)) continue;
        const uint32_t state = read32(base, 0x20), index = read32(base, 0x320);
        if (state != UINT32_MAX) current[d] = (state & 255) * 19200;
        if (index >= 40) continue;
        const uint32_t row = read32(base, 0x100 + 4 * index);
        if (row != UINT32_MAX) vote[d] = (row >> 30) ? (row & 255) * 19200 : 300000;
    }
    const int n = snprintf(dest, size, "OPD2404 EPSS: running_khz=%u,%u,%u,%u vote_khz=%u,%u,%u,%u\n",
        current[0], current[1], current[2], current[3], vote[0], vote[1], vote[2], vote[3]);
    return n > 0 && size_t(n) < size ? unsigned(n) : 0;
}

static void padReadDsiHost(uint64_t physical, unsigned errorGpio, PadDsiHost &state)
{
    auto host = padMapA750Mmio(physical, 0x1000, true);
    if (!host) return;
    const uintptr_t base = host->getVirtualAddress();
    state.control = read32(base, 0x04);
    if (state.control == UINT32_MAX) return;
    state.status = read32(base, 0x08);
    state.total = read32(base, 0x2c);
    state.fifo = read32(base, 0x0c);
    state.ack = read32(base, 0x68);
    state.lane = read32(base, 0xa8);
    state.phyError = read32(base, 0xb4);
    state.timeout = read32(base, 0xc0);
    state.clock = read32(base, 0x120);
    auto pin = padMapA750Mmio(0x0f100000 + errorGpio * 0x1000, 0x1000);
    state.errorPin = pin ? (read32(pin->getVirtualAddress(), 4) & 1) : UINT32_MAX;
    // The vendor catalogue dispatches v2.8 to the v2.2 host MISR implementation.
    if ((state.control & 3) == 3) {
        const uint32_t saved = read32(base, 0x364);
        if (saved != UINT32_MAX) {
            if (!(saved & (1u << 8))) {
                write32(base, 0x364, 0);
                __asm__ volatile("dsb sy" ::: "memory");
                write32(base, 0x364, 0x81000101u);
                __asm__ volatile("dsb sy" ::: "memory");
                IOSleep(80);
                state.misrMode = 1;
            } else state.misrMode = 2;
            if (read32(base, 0x364) & (1u << 8)) state.videoCrc = read32(base, 0x368);
            if (state.misrMode == 1) {
                write32(base, 0x364, saved);
                __asm__ volatile("dsb sy" ::: "memory");
            }
        }
    }
    __atomic_store_n(&state.ready, 1, __ATOMIC_RELEASE);
}

static void padReadPanelRegisters(PadPanelRegisters &state)
{
    __atomic_store_n(&state.phase, 1, __ATOMIC_RELEASE);
    const auto gcc = padMapA750Mmio(0x00127000, 0x1000);
    if (!gcc)
        return;
    state.ahb = read32(gcc->getVirtualAddress(), 4);
    state.axi = read32(gcc->getVirtualAddress(), 0xc);
    __atomic_store_n(&state.phase, 2, __ATOMIC_RELEASE);
    // Match the handoff checks for the AHB branch and the display GDSC.
    if (state.ahb == UINT32_MAX || !(state.ahb & 1) ||
        ((state.ahb & (1U << 31)) && !(state.ahb & 2)))
        return;
    const auto power = padMapA750Mmio(0x0af09000, 0x1000);
    if (!power)
        return;
    state.gdsc = read32(power->getVirtualAddress(), 0);
    state.domainState = read32(power->getVirtualAddress(), 4);
    __atomic_store_n(&state.phase, 3, __ATOMIC_RELEASE);
    if (state.domainState == UINT32_MAX || !(state.domainState & (1U << 16)) ||
        (state.domainState & (1U << 15)))
        return;
    const auto mdp = padMapA750Mmio(0x0ae00000, 0x46000, true);
    if (!mdp)
        return;
    __atomic_store_n(&state.phase, 4, __ATOMIC_RELEASE);
    const uintptr_t base = mdp->getVirtualAddress();
    state.mdpVersion = read32(base, 0);
    __atomic_store_n(&state.phase, 5, __ATOMIC_RELEASE);
    if (state.mdpVersion != 0xa0000000)
        return;
    const uint64_t beforeFrames = mach_absolute_time();
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned interface = 0x36000 + 0x1000 * i;
        const unsigned pipe = 0x5000 + 0x2000 * i;
        state.timing[i] = read32(base, interface);
        state.config[i] = read32(base, interface + 4);
        state.hsync[i] = read32(base, interface + 8);
        state.period[i] = read32(base, interface + 0x0c);
        state.vstart[i] = read32(base, interface + 0x1c);
        state.vend[i] = read32(base, interface + 0x24);
        state.fetch[i] = read32(base, interface + 0x170);
        state.firstFrame[i] = read32(base, interface + 0xac);
        state.source[i] = read32(base, pipe + 0x14);
        state.stride[i] = read32(base, pipe + 0x24);
    }
    // SM8650 layer mixer 0 and both video interfaces. The selectors sample
    // pixels reaching the respective hardware stages during this boot.
    constexpr unsigned controls[] = {0x45310, 0x36180, 0x37180};
    uint32_t saved[3];
    const bool active = state.timing[0] == 1 && state.timing[1] == 1;
    for (unsigned i = 0; i < 3; ++i) {
        saved[i] = active ? read32(base, controls[i]) : UINT32_MAX;
        if (saved[i] & (1u << 8))
            continue;
        write32(base, controls[i], 1u << 10);
        __asm__ volatile("dsb sy" ::: "memory");
        write32(base, controls[i], 0x80000101u | (i ? 1u << 24 : 0));
    }
    IOSleep(80);
    for (unsigned i = 0; i < 3; ++i) {
        if (saved[i] & (1u << 8))
            continue;
        state.crcStatus[i] = read32(base, controls[i]);
        state.crc[i] = read32(base, controls[i] + 4);
        write32(base, controls[i], saved[i]);
    }
    for (unsigned i = 0; i < 2; ++i)
        state.lastFrame[i] = read32(base, 0x360ac + 0x1000 * i);
    state.elapsedTicks = mach_absolute_time() - beforeFrames;
    __atomic_store_n(&state.phase, 6, __ATOMIC_RELEASE);
    // The live FDT names KTZ8866 HW_EN, ENP, ENN and the DSI panel reset.
    // The pineapple GPIO bank starts 1 MiB into the TLMM resource.
    const auto bias = padMapA750Mmio(0x0f159000, 3 * 0x1000);
    const auto reset = padMapA750Mmio(0x0f185000, 0x1000);
    if (bias && reset) {
        for (unsigned i = 0; i < 4; ++i) {
            const uintptr_t pin = i < 3 ? bias->getVirtualAddress() + i * 0x1000 :
                                          reset->getVirtualAddress();
            state.railConfig[i] = read32(pin, 0);
            state.railIo[i] = read32(pin, 4);
        }
        __atomic_store_n(&state.phase, 7, __ATOMIC_RELEASE);
    }
    if (active && state.lastFrame[0] != state.firstFrame[0] && state.lastFrame[1] != state.firstFrame[1]) {
        padReadDsiHost(0x0ae94000, 86, state.hosts[0]);
        padReadDsiHost(0x0ae96000, 43, state.hosts[1]);
        __atomic_store_n(&state.timingReady, 1u, __ATOMIC_RELEASE);
    }
}

static void padWatchPanelRegisters(void *, wait_result_t)
{
    IOSleep(5000);
    padReadPanelRegisters(padPanelRegisters[0]);
    if (padPanelRegisters[0].phase == 7) padObserveDpuHandoff();
    const unsigned window = PadGunyahWatchdog::diagnosticWindowSeconds();
    bool desktopSampled = false, lateSampled = false;
    for (unsigned elapsed = 5; elapsed <= window; elapsed += 5) {
        if (!desktopSampled && opd2404_desktop_processes_running() &&
            &native_legacy_copy_n && native_legacy_copy_n) {
            padReadPanelRegisters(padPanelRegisters[2]);
            desktopSampled = true;
        }
        const unsigned lateAt = window > 190 ? 185 : (window > 10 ? window - 5 : window);
        if (!lateSampled && elapsed >= lateAt) {
            padReadPanelRegisters(padPanelRegisters[1]);
            lateSampled = true;
        }
        if (desktopSampled && lateSampled)
            break;
        IOSleep(5000);
    }
    thread_terminate(current_thread());
}

static unsigned padCopyPanelRegisters(char *text, size_t capacity)
{
    unsigned used = padDpuHandoffReport(text, capacity);
    for (unsigned i = 0; i < kPadPanelSampleCount; ++i) {
        const auto &state = padPanelRegisters[i];
        const unsigned phase = __atomic_load_n(&state.phase, __ATOMIC_ACQUIRE);
        if (!phase)
            continue;
        const int bytes = snprintf(text + used, capacity - used,
            "OPD2404 panel registers: sample=%u phase=%u ahb=%08x axi=%08x gdsc=%08x gdsc_state=%08x mdp=%08x "
            "timing=%08x,%08x frame=%u:%u,%u:%u source=%08x,%08x stride=%u,%u "
            "mixer=%08x/%08x dsi0=%08x/%08x dsi1=%08x/%08x "
            "hw_en=%08x/%08x enp=%08x/%08x enn=%08x/%08x panel_reset=%08x/%08x\n",
            i, phase, phase >= 2 ? state.ahb : 0, phase >= 2 ? state.axi : 0,
            phase >= 3 ? state.gdsc : 0, phase >= 3 ? state.domainState : 0,
            phase >= 5 ? state.mdpVersion : 0,
            phase >= 6 ? state.timing[0] : 0, phase >= 6 ? state.timing[1] : 0,
            phase >= 6 ? state.firstFrame[0] : 0, phase >= 6 ? state.lastFrame[0] : 0,
            phase >= 6 ? state.firstFrame[1] : 0, phase >= 6 ? state.lastFrame[1] : 0,
            phase >= 6 ? state.source[0] : 0, phase >= 6 ? state.source[1] : 0,
            phase >= 6 ? state.stride[0] : 0, phase >= 6 ? state.stride[1] : 0,
            phase >= 6 ? state.crcStatus[0] : 0, phase >= 6 ? state.crc[0] : 0,
            phase >= 6 ? state.crcStatus[1] : 0, phase >= 6 ? state.crc[1] : 0,
            phase >= 6 ? state.crcStatus[2] : 0, phase >= 6 ? state.crc[2] : 0,
            phase >= 7 ? state.railConfig[0] : 0, phase >= 7 ? state.railIo[0] : 0,
            phase >= 7 ? state.railConfig[1] : 0, phase >= 7 ? state.railIo[1] : 0,
            phase >= 7 ? state.railConfig[2] : 0, phase >= 7 ? state.railIo[2] : 0,
            phase >= 7 ? state.railConfig[3] : 0, phase >= 7 ? state.railIo[3] : 0);
        if (bytes <= 0 || static_cast<size_t>(bytes) >= capacity - used)
            break;
        used += static_cast<unsigned>(bytes);
        for (unsigned link = 0; link < 2; ++link) {
            const auto &host = state.hosts[link];
            if (!__atomic_load_n(&host.ready, __ATOMIC_ACQUIRE)) continue;
            const int n = snprintf(text + used, capacity - used,
                "OPD2404 DSI host: sample=%u link=%u ctrl=%08x status=%08x fifo=%08x ack=%08x "
                "lane=%08x phy=%08x timeout=%08x clk=%08x misr_mode=%u crc=%08x error_gpio=%u\n",
                i, link, host.control, host.status, host.fifo, host.ack, host.lane,
                host.phyError, host.timeout, host.clock, host.misrMode, host.videoCrc, host.errorPin);
            if (n <= 0 || static_cast<size_t>(n) >= capacity - used) break;
            used += static_cast<unsigned>(n);
        }
    }
    return used;
}

static uint64_t padUplLastError;
static unsigned padUplErrorCount;
extern "C" void opd2404_upl_range_summary(uint64_t [6]);
static uint64_t padUplRange[6];
static unsigned padUplRangeState;

extern "C" void opd2404_record_upl_error(int error, uint32_t bytes)
{
    const uint64_t record = (static_cast<uint64_t>(bytes) << 32) | static_cast<uint32_t>(error);
    __atomic_store_n(&padUplLastError, record, __ATOMIC_RELEASE);
    __atomic_add_fetch(&padUplErrorCount, 1, __ATOMIC_RELAXED);
    unsigned expected = 0;
    if (error == KERN_NO_SPACE && __atomic_compare_exchange_n(&padUplRangeState, &expected, 1,
            false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
        opd2404_upl_range_summary(padUplRange);
        __atomic_store_n(&padUplRangeState, 2, __ATOMIC_RELEASE);
    }
}

static void __attribute__((format(printf, 4, 5)))
padAppendFmt(char *dst, size_t cap, size_t &used, const char *fmt, ...)
{
    if (used + 1 >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(dst + used, cap - used, fmt, ap);
    va_end(ap);
    if (n > 0) {
        const size_t avail = cap - 1 - used;
        used += static_cast<size_t>(n) < avail ? static_cast<size_t>(n) : avail;
    }
}

static size_t padAppendGpuAndWdtDiag(char *dst, size_t cap)
{
    if (!dst || cap < 64) return 0;
    size_t used = 0;
    padAppendFmt(dst, cap, used,
        "OPD2404 WDT: pmic_stage=%d apid=%d own=%d ts=%02x:%02x s1=%u s2=%u ctl=%02x en=%02x inten=%02x rt=%02x lat=%02x pshold=%02x/%02x pets=%u err=%u sdi_rc=%d(fn=%llx) tcsr=%x->%x\n",
        __atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE), gPmicWdtApid, gPmicWdtOwner,
        gPmicWdtType, gPmicWdtSubtype, gPmicWdtCurS1, gPmicWdtCurS2, gPmicWdtCurCtl, gPmicWdtCurEn,
        gPmicWdtCurIntEn, gPmicWdtCurRtSts, gPmicWdtCurLatSts,
        gPmicWdtCurPsHoldCtl, gPmicWdtCurPsHoldEn,
        __atomic_load_n(&gPmicWdtPets, __ATOMIC_RELAXED), __atomic_load_n(&gPmicWdtErrors, __ATOMIC_RELAXED),
        padWatchdogSdiRc, static_cast<unsigned long long>(padWatchdogSdiFn),
        padWatchdogTcsrBefore, padWatchdogTcsrAfter);
    if (opd2404_flip_stats) {
        padAppendFmt(dst, cap, used, "OPD2404 flips: %u,%u,%u,%u,%u\n",
            opd2404_flip_stats[0], opd2404_flip_stats[1], opd2404_flip_stats[2],
            opd2404_flip_stats[3], opd2404_flip_stats[4]);
    }
#if defined(XNU_PAD_A750_GRAPHICS)
    uint32_t sequence=0,issued=0,retired=0;
    if (&opd2404_gpu_progress && opd2404_gpu_progress.read(sequence,issued,retired)) {
        padAppendFmt(dst,cap,used,
            "OPD2404 GPU scheduler: checks=%u sampled=%u fences=%u:%u lock_ticks=%u busy_samples=%u\n",
            sequence,__atomic_load_n(&padWatchdogGpuProgress,__ATOMIC_RELAXED),issued,retired,
            __atomic_load_n(&padWatchdogGpuLockTicks,__ATOMIC_RELAXED),
            __atomic_load_n(&padWatchdogGpuBusySamples,__ATOMIC_RELAXED));
    }
    padAppendFmt(dst, cap, used,
        "OPD2404 A750: temp=%d peak_mhz=%u busy=%u ifpc=%u paused=%u pwrclk=%#x hfi=%u smmu_gf=%u reset_in_prog=%u\n",
        __atomic_load_n(&padDcvsTemperature, __ATOMIC_RELAXED),
        __atomic_load_n(&padDcvsPeakMHz, __ATOMIC_RELAXED),
        __atomic_load_n(&padDcvsBusy, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750IfpcActive, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750IfpcPaused, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750GfxPwrClkStatus, __ATOMIC_RELAXED),
        padA750HfiHealthy() ? 1u : 0u,
        __atomic_load_n(&padA750SmmuGlobalFault, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750ResetInProgress, __ATOMIC_RELAXED));
    padAppendFmt(dst, cap, used,
        "OPD2404 A750 rec: hangs=%u restarts=%u fails=%u r3=%u r4=%u r5=%u r6=%u r7=%u trace=%u,%u,%u,%u unstick=%u,%u\n",
        native_adreno_recovery[0], native_adreno_recovery[1], native_adreno_recovery[2],
        native_adreno_recovery[3], native_adreno_recovery[4], native_adreno_recovery[5],
        native_adreno_recovery[6], native_adreno_recovery[7],
        native_adreno_recover_trace[0], native_adreno_recover_trace[1],
        native_adreno_recover_trace[2], native_adreno_recover_trace[3],
        native_adreno_unstick[0], native_adreno_unstick[4]);
    padAppendFmt(dst, cap, used,
        "OPD2404 A750 irq/cf: fault=%#x cp=%#x prot=%#x hw=%#x rbbm=%#x storm=%u cf=%u cnt=%u far=%#llx syn=%#x,%#x fence=%u\n",
        __atomic_load_n(&padA750GpuIrqFaultStatus, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750GpuIrqCpStatus, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750GpuIrqCpProtect, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750GpuIrqCpHwFault, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750GpuIrqRbbmStatus, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750GpuIrqStormMasked, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750GpuContextFault, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750GpuContextFaultCount, __ATOMIC_RELAXED),
        static_cast<unsigned long long>(__atomic_load_n(&padA750GpuContextFaultFar, __ATOMIC_RELAXED)),
        __atomic_load_n(&padA750GpuContextFaultSyn0, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750GpuContextFaultSyn1, __ATOMIC_RELAXED),
        __atomic_load_n(&padA750GpuContextFaultFence, __ATOMIC_RELAXED));
#endif
    return used;
}

#if defined(XNU_PAD_A750_GRAPHICS)
extern "C" uint64_t opd2404_stall_job[12] __attribute__((weak_import));
extern "C" volatile uint32_t native_adreno_stall[] __attribute__((weak_import));
extern "C" volatile uint32_t native_adreno_stall_ring[10] __attribute__((weak_import));
extern "C" volatile uint32_t native_adreno_stall_mem[59] __attribute__((weak_import));
extern "C" volatile uint32_t native_adreno_stall_find[14] __attribute__((weak_import));
extern "C" volatile uint32_t native_adreno_stall_capture_status __attribute__((weak_import));
static void padWriteGpuHangTrace(uint32_t completed)
{
    const uint64_t token = __atomic_load_n(&padTraceToken, __ATOMIC_ACQUIRE);
    if (!token || !padTraceFirst || !gHost.ready || gSlotCount < 2) return;
    const unsigned seq = __atomic_add_fetch(&padGpuHangTraceCount, 1u, __ATOMIC_RELAXED);
    auto &sample = padGpuHangSample;
    memset(&sample, 0, sizeof(sample));
    memcpy(sample.magic, "PADBTGPU", sizeof(sample.magic));
    sample.token = token;
    sample.sequence = seq;
    sample.displayStage = &native_legacy_stage ? native_legacy_stage : 0;
    sample.ufsStep = native_ufs_root_step;
    uint64_t uptimeMs = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &uptimeMs);
    uptimeMs /= 1000000ULL;
    size_t used = snprintf(sample.text, sizeof(sample.text) - 512,
        "OPD2404 GPU HANG PRE-RESET: seq=%u uptime_ms=%llu completed=%u\n",
        seq, static_cast<unsigned long long>(uptimeMs), completed);
    if (used < sizeof(sample.text)) {
        used += padAppendGpuAndWdtDiag(sample.text + used, sizeof(sample.text) - used);
    }
    if (&opd2404_stall_job && opd2404_stall_job[0]) {
        static constexpr const char *fields[]={"fence","stranded","pid","ws","age_us","ring","queue",
            "ib_bytes","buffers","writes","replays","context"};
        padAppendFmt(sample.text,sizeof(sample.text),used,"GPU job:");
        for (unsigned i=0;i<12;++i)
            padAppendFmt(sample.text,sizeof(sample.text),used," %s=%llu",fields[i],
                static_cast<unsigned long long>(opd2404_stall_job[i]));
        padAppendFmt(sample.text,sizeof(sample.text),used,"\n");
    }
    // Use the scheduler's pre-reset snapshot only. No new GPU accesses
    // while the hardware is wedged. The reserved record is token-bound.
    if (&native_adreno_stall_capture_status && !native_adreno_stall_capture_status) {
        padAppendFmt(sample.text,sizeof(sample.text),used,
            "GPU source: fence=%u ifpc=%u gx=%u busy=%#x shadow=%u scratch2=%u\n",
            padStallSource.fence,padStallSource.ifpc,padStallSource.valid,
            padStallSource.busy,padStallSource.shadow,padStallSource.scratch);
        auto words=[&](const char *label,const volatile uint32_t *p,unsigned count) {
            if (!p) return;
            padAppendFmt(sample.text,sizeof(sample.text),used,"GPU %s:",label);
            for (unsigned i=0;i<count;++i)
                padAppendFmt(sample.text,sizeof(sample.text),used," %08x",p[i]);
            padAppendFmt(sample.text,sizeof(sample.text),used,"\n");
        };
        words("CP",native_adreno_stall,2+NativeAdrenoRingStallWords);
        words("ring",native_adreno_stall_ring,10);
        words("IB",native_adreno_stall_mem,59);
        words("branch",native_adreno_stall_find,14);
        // Snap the executing ring, not just the last submitted IB. BV can
        // already be inside the epilogue while BR's RPTR is block-aligned.
        if (&native_adreno_stall && padA750GpuBuffers[1].cpu && padA750GpuBuffers[2].cpu) {
            const auto *rb=static_cast<const volatile uint32_t *>(padA750GpuBuffers[1].cpu);
            const unsigned mask=unsigned(padA750GpuExtents[1].bytes/4)-1;
            const unsigned start=(native_adreno_stall[10]-32)&mask;
            uint64_t begin=0,end=0;
            const uint32_t state=padA750CpRing.timeline(completed,&begin,&end);
            const auto *f=static_cast<const volatile uint32_t *>(padA750GpuBuffers[2].cpu);
            padAppendFmt(sample.text,sizeof(sample.text),used,
                "GPU timeline: br=%u bv=%u state=%u begin=%llu end=%llu start=%u\n",
                f[1],f[3],state,static_cast<unsigned long long>(begin),static_cast<unsigned long long>(end),start);
            padAppendFmt(sample.text,sizeof(sample.text),used,"GPU RB:");
            for (unsigned i=0;i<96;++i)
                padAppendFmt(sample.text,sizeof(sample.text),used," %08x",rb[(start+i)&mask]);
            padAppendFmt(sample.text,sizeof(sample.text),used,"\n");
        }
    }
    sample.textBytes = static_cast<uint32_t>(strnlen(sample.text, sizeof(sample.text)));
    (void)hostWrite4k(0, padTraceFirst + kPadGpuHangSector, 1, &sample, true);
}
#endif

extern "C" void opd2404_ufs_panic_trace(const char *format, va_list *arguments)
{
    // Stamp per-CPU timer watchdog AND shorten external PMIC hardware watchdog FIRST
    // so if UFS write hangs or wedges the SoC, Layer 1 resets in 3s and PMIC resets in 10s.
    if (&armcpu_wdt_panic_cnt) {
        const uint64_t now = PadGunyahWatchdog::counter();
        uint64_t expected = 0;
        __atomic_compare_exchange_n(&armcpu_wdt_panic_cnt, &expected, now ? now : 1ULL, false,
            __ATOMIC_RELEASE, __ATOMIC_RELAXED);
    }
    opd2404_pmic_wdt_arm_emergency(10u);
    if (!PadGunyahWatchdog::enabled()) {
        (void)PadGunyahWatchdog::call(0x86000008, 28000, 32000);
        (void)PadGunyahWatchdog::call(0x86000005, 3);
    }

    const uint64_t token = __atomic_load_n(&padTraceToken, __ATOMIC_ACQUIRE);
    // The existing panic transport reserves the last command slot when the
    // controller has multiple slots. A single-slot host may have live DMA.
    if (token && gHost.ready && gSlotCount >= 2 &&
        !__atomic_exchange_n(&padPanicStarted, 1, __ATOMIC_RELAXED)) {
        auto &sample = padPanicSample;
        memset(&sample, 0, sizeof(sample));
        memcpy(sample.magic, "PADBTPAN", sizeof(sample.magic));
        sample.token = token;
        sample.sequence = kPadPanicSector;
        sample.displayStage = &native_legacy_stage ? native_legacy_stage : 0;
        sample.ufsStep = native_ufs_root_step;
        if (format && arguments) {
            va_list copy;
            va_copy(copy, *arguments);
            vsnprintf(sample.text, sizeof(sample.text) - 1024, format, copy);
            va_end(copy);
        } else {
            snprintf(sample.text, sizeof(sample.text) - 1024, "%s", format ? format : "panic(null)");
        }
        sample.textBytes = static_cast<uint32_t>(strnlen(sample.text, sizeof(sample.text)));
        uintptr_t frames[24];
        const unsigned frameCount = backtrace(frames, sizeof(frames) / sizeof(frames[0]), nullptr, nullptr);
        size_t used = sample.textBytes;
        used += snprintf(sample.text + used, sizeof(sample.text) - used,
            "\nOPD2404 panic stack: slide=0x%llx frames=", static_cast<unsigned long long>(vm_kernel_slide));
        for (unsigned index = 0; index < frameCount && used + 24 < sizeof(sample.text); ++index) {
            used += snprintf(sample.text + used, sizeof(sample.text) - used,
                " 0x%llx", static_cast<unsigned long long>(frames[index]));
        }
        const uint64_t uplError = __atomic_load_n(&padUplLastError, __ATOMIC_ACQUIRE);
        if (used + 128 < sizeof(sample.text)) {
            used += snprintf(sample.text + used, sizeof(sample.text) - used,
                "\nOPD2404 ubc_upl_map errors=%u last_kr=%u upl_bytes=%u\n",
                __atomic_load_n(&padUplErrorCount, __ATOMIC_RELAXED),
                static_cast<unsigned>(uplError), static_cast<unsigned>(uplError >> 32));
        }
        if (used + 180 < sizeof(sample.text) && __atomic_load_n(&padUplRangeState, __ATOMIC_ACQUIRE) == 2) {
            used += snprintf(sample.text + used, sizeof(sample.text) - used,
                "OPD2404 shared VA bytes=%llu free=%llu largest=%llu entries=%llu largest_tag=%llu tag_bytes=%llu\n",
                padUplRange[0], padUplRange[1], padUplRange[2], padUplRange[3], padUplRange[4], padUplRange[5]);
        }
        if (used + 64 < sizeof(sample.text)) {
            used += padAppendGpuAndWdtDiag(sample.text + used, sizeof(sample.text) - used);
        }
        sample.textBytes = static_cast<uint32_t>(strnlen(sample.text, sizeof(sample.text)));

        if (padTraceFirst) {
            gHostPanic = true;
            hostWrite4k(0, padTraceFirst + kPadPanicSector, 1, &sample, true);
        }
    }

    // Trigger unified single-CPU reset (4s PMIC hard-reset + SDI disable + single PSCI + 1s PMIC fallback).
    padSafeEmergencyReset(0u, false);
}

extern "C" unsigned opd2404_pogo_report(char *, size_t);
extern "C" unsigned opd2404_touch_report(char *, size_t, bool);
#ifdef XNU_PAD_IRIS33
extern "C" void opd2404_iris33_start(uintptr_t);
extern "C" unsigned opd2404_iris33_report(char *, size_t);
#endif
extern "C" unsigned opd2404_board_clock_report(char *, size_t) __attribute__((weak_import));
extern "C" unsigned opd2404_bluetooth_report(char *, size_t) __attribute__((weak_import));
extern "C" unsigned opd2404_backlight_report(char *, size_t) __attribute__((weak_import));
extern "C" unsigned opd2404_pmic_report(char *, size_t) __attribute__((weak_import));
extern "C" unsigned opd2404_charger_report(char *, size_t) __attribute__((weak_import));
extern "C" unsigned opd2404_power_button_report(char *, size_t) __attribute__((weak_import));
extern "C" void opd2404_touch_start(void);

static uint32_t padFrameWrites, padFrameBlocks, padCapturedFrames;

static void padCopyBootMessages(PadBootTraceSample *sample, uint64_t elapsedMs)
{
    const struct msgbuf *messages = msgbufp;
    uint64_t tcr;
    __asm__ volatile("mrs %0, tcr_el1" : "=r"(tcr));
    memset(sample->text, 0, sizeof(sample->text));
    uint64_t uptimeNs = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &uptimeNs);
    const int prefix = snprintf(sample->text, sizeof(sample->text),
        "OPD2404 trace TCR_EL1=0x%llx\n"
        "OPD2404 trace elapsed_ms=%llu uptime_ms=%llu\n"
        "OPD2404 CPU online: count=%u registered=%u user=%u stage=%u,%u,%u,%u,%u,%u,%u,%u fail=%u,%u,%u,%u,%u,%u,%u,%u psci=%d,%d,%d,%d,%d,%d,%d,%d driver_done=%u sched_done=%u\n"
        "OPD2404 RAM: actual=%llu maximum=%llu outside_pages=%u outside_refused=%u page_bytes=%llu eligible_outside=%llu shared_va=%llu\n"
        "OPD2404 watchdog: desktop_keepalive=%u\n"
        "OPD2404 vnodes: desired=%d allocated=%ld free=%ld dead=%ld\n"
        "OPD2404 text fixups: parsed=%u applied=%u\n"
        "OPD2404 GOP: client_pid=%d frames=%u copies=%llu retirements=%u swaps=%u swap_reason=%u prepare=%u transfers=%u transfer_status=%08x watchdog_refreshes=%u watchdog_service=%d boot_stage=%d timesync_interface=%d\n"
        "OPD2404 IRQ totals: typer=%08x secondary_requested=%u secondary_running=%u sent=%llu timer=%u,%u,%u,%u,%u,%u,%u,%u ipi=%u,%u,%u,%u,%u,%u,%u,%u spi_config=%08x\n",
        (unsigned long long)tcr, static_cast<unsigned long long>(elapsedMs),
        static_cast<unsigned long long>(uptimeNs / 1000000),
        processor_avail_count, real_ncpus, processor_avail_count_user,
        armcpu_smp_step[0], armcpu_smp_step[1], armcpu_smp_step[2], armcpu_smp_step[3],
        armcpu_smp_step[4], armcpu_smp_step[5], armcpu_smp_step[6], armcpu_smp_step[7],
        armcpu_smp_fail[0], armcpu_smp_fail[1], armcpu_smp_fail[2], armcpu_smp_fail[3],
        armcpu_smp_fail[4], armcpu_smp_fail[5], armcpu_smp_fail[6], armcpu_smp_fail[7],
        armcpu_smp_psci_rc[0], armcpu_smp_psci_rc[1], armcpu_smp_psci_rc[2], armcpu_smp_psci_rc[3],
        armcpu_smp_psci_rc[4], armcpu_smp_psci_rc[5], armcpu_smp_psci_rc[6], armcpu_smp_psci_rc[7],
        armcpu_cpu_init_completed, unsigned(sched_is_cpu_init_completed()),
        static_cast<unsigned long long>(mem_actual), static_cast<unsigned long long>(max_mem_actual),
        ml_outside_memory_pages, ml_outside_memory_refused, static_cast<unsigned long long>(page_size),
        static_cast<unsigned long long>(padOutsideEligibleBytes), static_cast<unsigned long long>(opd2404_shared_va_size()),
        __atomic_load_n(&padDesktopKeepalive, __ATOMIC_ACQUIRE) ? 1u : 0u,
        desiredvnodes, numvnodes, freevnodes, deadvnodes,
        __atomic_load_n(&cs_text_fixup_parsed, __ATOMIC_RELAXED),
        __atomic_load_n(&cs_text_fixup_applied, __ATOMIC_RELAXED),
        &native_legacy_client_pid ? native_legacy_client_pid : 0,
        &native_legacy_frame_count ? native_legacy_frame_count : 0,
        &native_legacy_copy_n ? native_legacy_copy_n : 0,
        &native_legacy_retirement_calls ? native_legacy_retirement_calls : 0,
        &native_legacy_swap_validation_calls ? native_legacy_swap_validation_calls : 0,
        &native_legacy_swap_validation_reason ? native_legacy_swap_validation_reason : 0,
        &native_legacy_prepare_calls ? native_legacy_prepare_calls : 0,
        &native_legacy_transfer_calls ? native_legacy_transfer_calls : 0,
        &native_legacy_transfer_status ? static_cast<unsigned>(native_legacy_transfer_status) : UINT32_MAX,
        __atomic_load_n(&padWatchdogRefreshes, __ATOMIC_RELAXED),
        __atomic_load_n(&opd2404_watchdog_service_state, __ATOMIC_ACQUIRE),
        __atomic_load_n(&opd2404_watchdog_boot_stage, __ATOMIC_ACQUIRE),
        &opd2404_timesync_interface_state ? __atomic_load_n(&opd2404_timesync_interface_state, __ATOMIC_ACQUIRE) : 0,
        armcpu_gic_boot[3], armcpu_smp_requested, armcpu_smp_running,
        __atomic_load_n(&armcpu_ipi_sent, __ATOMIC_RELAXED),
        armcpu_core_timer[0], armcpu_core_timer[1], armcpu_core_timer[2], armcpu_core_timer[3],
        armcpu_core_timer[4], armcpu_core_timer[5], armcpu_core_timer[6], armcpu_core_timer[7],
        armcpu_core_sgi[0], armcpu_core_sgi[1], armcpu_core_sgi[2], armcpu_core_sgi[3],
        armcpu_core_sgi[4], armcpu_core_sgi[5], armcpu_core_sgi[6], armcpu_core_sgi[7], armcpu_pad_spi_ipi_config);
    sample->textBytes = prefix > 0 && prefix < static_cast<int>(sizeof(sample->text))
        ? static_cast<uint32_t>(prefix) : 0;
    if (sample->sequence <= 10)
        sample->textBytes += padReportWifiPcie(sample->text + sample->textBytes,
            sizeof(sample->text) - sample->textBytes);
    if (sample->sequence % 8 == 5)
        sample->textBytes += padCpuClockReport(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);
    if (opd2404_display_cadence && sample->sequence % 4 == 1) {
        size_t room = sizeof(sample->text) - sample->textBytes;
        int n = snprintf(sample->text + sample->textBytes, room, "OPD2404 direct cadence: consecutive=%u longest=%u adjacent=%u before=%u after=%u both=%u prep=%u,%u,%u,%u,%u\n",
            opd2404_display_cadence[0], opd2404_display_cadence[1], opd2404_display_cadence[2],
            opd2404_display_cadence[3], opd2404_display_cadence[4], opd2404_display_cadence[5],
            opd2404_display_cadence[6], opd2404_display_cadence[7], opd2404_display_cadence[8],
            opd2404_display_cadence[9], opd2404_display_cadence[10]);
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
    }
    if (opd2404_dpu_interrupts && sample->sequence % 16 == 7) {
        size_t room = sizeof(sample->text) - sample->textBytes;
        int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 display IRQ: enable=%08x status=%08x enable2=%08x underrun_pixels=%u,%u\n",
            opd2404_dpu_interrupts[0], opd2404_dpu_interrupts[1], opd2404_dpu_interrupts[2],
            opd2404_dpu_interrupts[3], opd2404_dpu_interrupts[4]);
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
    }
    if (opd2404_present_us && native_legacy_direct && sample->sequence % 4 == 2) {
        size_t room = sizeof(sample->text) - sample->textBytes;
        int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 presentation time: flush_us=%llu latch_us=%llu fence_us=%u waits=%u over_8ms=%u scanout_clean_bytes=%llu\n",
            (unsigned long long)__atomic_load_n(&opd2404_present_us[0], __ATOMIC_RELAXED),
            (unsigned long long)__atomic_load_n(&opd2404_present_us[1], __ATOMIC_RELAXED),
            native_legacy_direct[10], native_legacy_direct[9], native_legacy_direct[13],
            &opd2404_scanout_clean_bytes ? __atomic_load_n(&opd2404_scanout_clean_bytes, __ATOMIC_RELAXED) : 0ull);
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
    }
    if (opd2404_vblank_stats && sample->sequence % 8 == 3) {
        size_t room = sizeof(sample->text) - sample->textBytes;
        int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 vblank: stage=%u irqs=%u callbacks=%u notifications=%u stray=%u timer=%u\n",
            opd2404_vblank_stats[0], opd2404_vblank_stats[1], opd2404_vblank_stats[2],
            opd2404_vblank_stats[3], opd2404_vblank_stats[4], opd2404_vblank_stats[5]);
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
    }
#if defined(XNU_PAD_A750_GRAPHICS)
    if (opd2404_cache_ranges && sample->sequence % 8 == 4) {
        uint64_t counters[4], ns = 0;
        for (unsigned i = 0; i < 4; ++i)
            counters[i] = __atomic_load_n(&opd2404_cache_ranges[i], __ATOMIC_RELAXED);
        absolutetime_to_nanoseconds(counters[3], &ns);
        size_t room = sizeof(sample->text) - sample->textBytes;
        int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 A750 cache-ranges: bytes=%llu fragments=%llu batches=%llu elapsed_us=%llu worker_bytes=%llu canceled_bytes=%llu rw_pin_snoop_bytes=%llu warm_limited=%u cooling=%u tsens_retry_ok=%u tsens_invalid=%u busy_invalid=%u hot=%u\n",
            counters[0], counters[1], counters[2], ns / 1000,
            opd2404_read_worker ? __atomic_load_n(&opd2404_read_worker[0], __ATOMIC_RELAXED) : 0ull,
            opd2404_read_worker ? __atomic_load_n(&opd2404_read_worker[1], __ATOMIC_RELAXED) : 0ull,
            __atomic_load_n(&opd2404_snooped_imports[2], __ATOMIC_RELAXED),
            __atomic_load_n(&padWarmLimitSamples, __ATOMIC_RELAXED),
            __atomic_load_n(&padCoolingSamples, __ATOMIC_RELAXED),
            __atomic_load_n(&padSensorRetriesRecovered, __ATOMIC_RELAXED),
            __atomic_load_n(&padInvalidSensors, __ATOMIC_RELAXED),
            __atomic_load_n(&padInvalidBusySamples, __ATOMIC_RELAXED),
            __atomic_load_n(&padHotSamples, __ATOMIC_RELAXED));
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
#ifdef XNU_PAD_A750_SCOPED_IMPORTS
        room = sizeof(sample->text) - sample->textBytes;
        n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 A750 scoped-imports: submits=%llu skipped_imports=%llu acquires=%llu write_handles=%llu\n",
            __atomic_load_n(&opd2404_scoped_maintenance[0], __ATOMIC_RELAXED),
            __atomic_load_n(&opd2404_scoped_maintenance[1], __ATOMIC_RELAXED),
            __atomic_load_n(&opd2404_scoped_maintenance[2], __ATOMIC_RELAXED),
            __atomic_load_n(&opd2404_scoped_maintenance[3], __ATOMIC_RELAXED));
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
#endif
#ifdef XNU_PAD_A750_BATCH_RETIRE
        room = sizeof(sample->text) - sample->textBytes;
        n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 A750 retire-groups: jobs=%llu vm_acquires=%llu\n",
            __atomic_load_n(&opd2404_gpu_retire_groups[0], __ATOMIC_RELAXED),
            __atomic_load_n(&opd2404_gpu_retire_groups[1], __ATOMIC_RELAXED));
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
#endif
    }
    if (opd2404_swap_queue && opd2404_display_queue_events && sample->sequence % 8 == 1) {
        size_t room = sizeof(sample->text) - sample->textBytes;
        int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 A750 swap-queue: sampled=%llu overlapping=%llu after_latch_us=%llu validated_to_submit_us=%llu max_depth=%llu timing_queries=%u queue_clears=%u discarded=%u history_capacity=%u history_skipped=%llu committed=%llu next_queued=%llu current_changed=%llu\n",
            opd2404_swap_queue[0], opd2404_swap_queue[1], opd2404_swap_queue[2],
            opd2404_swap_queue[3], opd2404_swap_queue[4],
            __atomic_load_n(&opd2404_display_queue_events[0], __ATOMIC_RELAXED),
            __atomic_load_n(&opd2404_display_queue_events[1], __ATOMIC_RELAXED),
            __atomic_load_n(&opd2404_display_queue_events[2], __ATOMIC_RELAXED),
            &native_legacy_ring_cap ? native_legacy_ring_cap : 0,
            &opd2404_swap_history_skipped ? __atomic_load_n(&opd2404_swap_history_skipped, __ATOMIC_RELAXED) : 0,
            opd2404_committed_swaps ? opd2404_committed_swaps[0] : 0,
            opd2404_committed_swaps ? opd2404_committed_swaps[1] : 0,
            opd2404_committed_swaps ? opd2404_committed_swaps[2] : 0);
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
    }
    if (sample->sequence % 8 == 4) {
        size_t room = sizeof(sample->text) - sample->textBytes;
        int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 A750 table-switch: aperture=%u scm=%08x check=%08x mode=%u cp=%u cpu=%u steps=%x,%x,%x,%x,%x fence=%u sleeps=%u timeouts=%u\n",
            native_adreno_cp_aperture[0], native_adreno_cp_aperture[1], native_adreno_cp_aperture[2],
            native_adreno_cp_aperture[3], native_adreno_table_switches[0], native_adreno_table_switches[1],
            native_adreno_cp_check[0], native_adreno_cp_check[1], native_adreno_cp_check[2],
            native_adreno_cp_check[3], native_adreno_cp_check[4], native_adreno_cp_check[5],
            __atomic_load_n(&padGpuIdleSleeps, __ATOMIC_RELAXED), __atomic_load_n(&padGpuIdleTimeouts, __ATOMIC_RELAXED));
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
    }
    if (sample->sequence % 8 == 7) {
        size_t room = sizeof(sample->text) - sample->textBytes;
        int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 fence queries: unavailable=%u busy_lock=%u sampled=%u unknown=%u\n"
            "OPD2404 A750 display-wake: armed=%u delivered=%u consumed=%u clean_worker=%u clean_inline=%u clean_crossed=%u soft_consumed=%llu dispatch_us=%llu dispatch_crossed=%llu gate_ready=%u gate_retry=%u\n",
            padFenceQueries[0], padFenceQueries[1], padFenceQueries[2], padFenceQueries[3],
            opd2404_gpu_fence_wakeups ? __atomic_load_n(&opd2404_gpu_fence_wakeups[0], __ATOMIC_RELAXED) : 0,
            opd2404_gpu_fence_wakeups ? __atomic_load_n(&opd2404_gpu_fence_wakeups[1], __ATOMIC_RELAXED) : 0,
            &opd2404_gpu_fence_snapshots ? __atomic_load_n(&opd2404_gpu_fence_snapshots, __ATOMIC_RELAXED) : 0,
            opd2404_scanout_clean_frames ? __atomic_load_n(&opd2404_scanout_clean_frames[0], __ATOMIC_RELAXED) : 0,
            opd2404_scanout_clean_frames ? __atomic_load_n(&opd2404_scanout_clean_frames[1], __ATOMIC_RELAXED) : 0,
            opd2404_scanout_clean_frames ? __atomic_load_n(&opd2404_scanout_clean_frames[2], __ATOMIC_RELAXED) : 0,
            opd2404_fence_dispatch ? __atomic_load_n(&opd2404_fence_dispatch[0], __ATOMIC_RELAXED) : 0,
            opd2404_fence_dispatch ? __atomic_load_n(&opd2404_fence_dispatch[1], __ATOMIC_RELAXED) : 0,
            opd2404_fence_dispatch ? __atomic_load_n(&opd2404_fence_dispatch[2], __ATOMIC_RELAXED) : 0,
            opd2404_fence_gate ? __atomic_load_n(&opd2404_fence_gate[0], __ATOMIC_RELAXED) : 0,
            opd2404_fence_gate ? __atomic_load_n(&opd2404_fence_gate[1], __ATOMIC_RELAXED) : 0);
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
    }
#endif
#if defined(XNU_PAD_A750_GMU_FIRMWARE)
    if (padGpuCache.stage && sample->sequence % 16 == 9) {
        const auto &s = padGpuCache;
        size_t room = sizeof(sample->text) - sample->textBytes;
        int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 A750 system-cache: stage=%u version=%08x banks=%u config=%08x ways=%08x writes=%08x before=%08x after=%08x gbif=%08x,%08x bank=%u offset=%03x observed=%08x htw_stage=%u htw_config=%08x htw_after=%08x htw_bank=%u htw_offset=%x htw_observed=%08x\n",
            s.stage, s.version, s.banks, s.config, s.ways, s.writeMask, s.before, s.after, s.route[0], s.route[1],
            s.bank, s.offset, s.observed, padGpuHtwCache.stage, padGpuHtwCache.config, padGpuHtwCache.after,
            padGpuHtwCache.bank, padGpuHtwCache.offset, padGpuHtwCache.observed);
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
    }
#endif
    if (__atomic_load_n(&padWifiPowerReady, __ATOMIC_ACQUIRE) && sample->sequence % 8 == 4) {
        const auto &w = padWifiPower;
        size_t room = sizeof(sample->text) - sample->textBytes;
        int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 WiFi power: attempts=%u step=%u rails=%u gdsc=%08x,%08x clocks=%x phy=%x root=%08x ltssm=%x ep=%08x bar=%08x mhi=%08x bhi=%x ee=%x bank=%u slot=%u sid=%08x,%08x,%08x\n",
            w.attempts, w.step, w.rails, w.core, w.domain, w.clocks, w.phy, w.root, w.ltssm, w.endpoint, w.bar, w.version, w.bhi, w.ee, w.bank, w.slot, w.sidRoot, w.sidRadio, w.sidConfig);
        if (n > 0 && static_cast<size_t>(n) < room) sample->textBytes += n;
    }
#if defined(XNU_PAD_WIFI_STACK)
    if (sample->sequence % 4 == 2)
        sample->textBytes += opd2404_wifi_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);
#endif
    if (opd2404_panel_mode && opd2404_panel_mode[0] && sample->sequence % 8 == 3) {
        size_t room = sizeof(sample->text) - sample->textBytes;
        int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 panel mode: stage=%u hz=%u counters=%u,%u\n",
            opd2404_panel_mode[0], opd2404_panel_mode[1], opd2404_panel_mode[2], opd2404_panel_mode[3]);
        if (n > 0 && static_cast<size_t>(n) < room) sample->textBytes += n;
    }
    // One link per sample keeps the boot trace within its sector budget.
    // Repeat the observation so sequential sectors that wrap retain timing.
    if ((sample->sequence % 12) < 2) {
        unsigned i = sample->sequence % 2;
        const auto &panel = padPanelRegisters[0];
        if (__atomic_load_n(&panel.timingReady, __ATOMIC_ACQUIRE)) {
            size_t room = sizeof(sample->text) - sample->textBytes;
            int n = snprintf(sample->text + sample->textBytes, room,
                "OPD2404 timing: link=%u h=%08x period=%u vstart=%u vend=%u fetch=%u config=%08x dsi=%08x frames=%u ticks=%llu\n",
                i, panel.hsync[i], panel.period[i], panel.vstart[i], panel.vend[i], panel.fetch[i],
                panel.config[i], panel.hosts[i].total, panel.lastFrame[i] - panel.firstFrame[i], panel.elapsedTicks);
            if (n > 0 && static_cast<size_t>(n) < room) sample->textBytes += n;
        }
    }
    sample->textBytes += opd2404_pogo_report(sample->text + sample->textBytes,
        sizeof(sample->text) - sample->textBytes);
#if defined(XNU_PAD_A750_GRAPHICS)
    if (sample->sequence % 16 == 10) {
        unsigned largest = 0;
        for (unsigned i = 1; i < 24; ++i)
            if (native_adreno_import_owners[i][1] > native_adreno_import_owners[largest][1]) largest = i;
        const size_t room = sizeof(sample->text) - sample->textBytes;
        const int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 surface-cache: owner_pid=%u owner_kib=%u owner_count=%u total_imports=%u total_kib=%u created=%u\n",
            native_adreno_import_owners[largest][0], native_adreno_import_owners[largest][1],
            native_adreno_import_owners[largest][2], native_adreno_import_memory[0],
            native_adreno_import_memory[1], native_adreno_import_memory[3]);
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
    }
#endif
    if (sample->sequence % 16 == 6) {
        uint64_t spinTicks = 0, spinNs = 0;
        for (unsigned slot = 0; slot < kSlots; ++slot)
            spinTicks += gSlotSpin[slot].ticks;
        absolutetime_to_nanoseconds(spinTicks, &spinNs);
        const size_t room = sizeof(sample->text) - sample->textBytes;
        const int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 storage-wait: interrupt_mode=%u irqs=%llu sleeps=%llu timeouts=%llu frame_writes=%u frame_blocks=%u frames=%u"
            " spin_budget_us=%u spin_ms=%llu under50=%llu under100=%llu under200=%llu under400=%llu over400=%llu\n",
            native_ufs_irq_mode, native_ufs_irqs, native_ufs_irq_sleeps, gIrqTimeouts, padFrameWrites, padFrameBlocks, padCapturedFrames,
            gSpinUs, spinNs / 1000000, gWaitRange[0], gWaitRange[1], gWaitRange[2], gWaitRange[3], gWaitRange[4]);
        if (n > 0 && size_t(n) < room) sample->textBytes += n;
    }
#ifdef XNU_PAD_IRIS33
    if (sample->sequence % 16 == 1)
        sample->textBytes += opd2404_iris33_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);
#endif
    if (opd2404_board_clock_report && sample->sequence % 16 == 2)
        sample->textBytes += opd2404_board_clock_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);
    if (opd2404_bluetooth_report && sample->sequence % 4 == 0)
        sample->textBytes += opd2404_bluetooth_report(sample->text + sample->textBytes, sizeof(sample->text) - sample->textBytes);
    if (opd2404_backlight_report && sample->sequence % 8 == 6)
        sample->textBytes += opd2404_backlight_report(sample->text + sample->textBytes,
            sizeof(sample->text) - sample->textBytes);
    if (opd2404_pmic_report && sample->sequence % 4 == 1)
        sample->textBytes += opd2404_pmic_report(sample->text + sample->textBytes,
            sizeof(sample->text) - sample->textBytes);
    if (opd2404_charger_report && sample->sequence % 8 == 4)
        sample->textBytes += opd2404_charger_report(sample->text + sample->textBytes,
            sizeof(sample->text) - sample->textBytes);
    if (opd2404_power_button_report)
        sample->textBytes += opd2404_power_button_report(sample->text + sample->textBytes,
            sizeof(sample->text) - sample->textBytes);
    if (opd2404_display_power_report)
        sample->textBytes += opd2404_display_power_report(sample->text + sample->textBytes,
            sizeof(sample->text) - sample->textBytes);
    if (opd2404_flip_stats) {
        const size_t room = sizeof(sample->text) - sample->textBytes;
        const int n = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 flip: stage=%u submitted=%u latched=%u slow=%u latch_us=%u views=%u:%u map_us=%u flush_us=%u direct=%u\n",
            opd2404_flip_stats[0], opd2404_flip_stats[1], opd2404_flip_stats[2],
            opd2404_flip_stats[3], opd2404_flip_stats[4],
            opd2404_source_views ? opd2404_source_views[0] : 0,
            opd2404_source_views ? opd2404_source_views[1] : 0,
            opd2404_source_views ? opd2404_source_views[2] : 0,
            opd2404_source_views ? opd2404_source_views[3] : 0,
            &opd2404_direct_latches ? __atomic_load_n(&opd2404_direct_latches, __ATOMIC_RELAXED) : 0);
        if (n > 0 && static_cast<size_t>(n) < room) sample->textBytes += n;
    }
    // SPI handoff registers are fixed after startup. Keep the live finger
    // timestamps every sample and leave room for the GPU submit timings.
    sample->textBytes += opd2404_touch_report(sample->text + sample->textBytes,
        sizeof(sample->text) - sample->textBytes, sample->sequence % 8 == 0);
    // Keep live client fences ahead of the one-time firmware reports in each 4 KiB record.
#if defined(XNU_PAD_A750_GRAPHICS)
    if (__atomic_load_n(&padA750GraphicsReady, __ATOMIC_ACQUIRE) && sample->textBytes) {
        uint32_t closed = 0, issued = 0, completed = 0;
        const uint32_t opened = native_adreno_publish_stats(&closed);
        const bool fence = native_adreno_fences(&issued, &completed);
        const size_t capacity = sizeof(sample->text) - sample->textBytes;
        const unsigned cacheStage = __atomic_load_n(&padCoherenceStage, __ATOMIC_ACQUIRE);
        const uint32_t emptyCounts[2][3] = {};
        const auto *cacheCounts = cacheStage ? padCoherenceCounts : emptyCounts;
        const int bytes = snprintf(sample->text + sample->textBytes, capacity,
            "OPD2404 A750 graphics-progress: clients=%u:%u known_fence=%u fence=%u:%u\n"
            "OPD2404 A750 dvfs: stage=%u level=%u peak_mhz=%u busy_pct=%u temp_deci_c=%d changes=%u errors=%u bcl=%u bcl_error=%x display_boosts=%u gx_active_mhz=%u gx_peak_mhz=%u gx_samples=%u ab_state=%u ab_votes=%u\n"
            "OPD2404 A750 coherence: stage=%u nc=%u:%u:%u wb=%u:%u:%u words=1024 dirty_lines=64 import_nc_old=%u import_wb_fresh=%u imported_read=%u read_maps=%llu read_bytes=%llu\n",
            opened, closed, fence, issued, completed, __atomic_load_n(&padDcvsState, __ATOMIC_RELAXED), native_gpu_dcvs[1],
            __atomic_load_n(&padDcvsPeakMHz, __ATOMIC_RELAXED), __atomic_load_n(&padDcvsBusy, __ATOMIC_RELAXED),
            __atomic_load_n(&padDcvsTemperature, __ATOMIC_RELAXED), native_gpu_dcvs[2], native_gpu_dcvs[3],
            __atomic_load_n(&padDcvsBcl, __ATOMIC_RELAXED), __atomic_load_n(&padDcvsBclError, __ATOMIC_RELAXED),
            __atomic_load_n(&padDisplayBoosts, __ATOMIC_RELAXED),
            __atomic_load_n(&padRbbmCyclesMHz, __ATOMIC_RELAXED), __atomic_load_n(&padRbbmPeakMHz, __ATOMIC_RELAXED),
            __atomic_load_n(&padRbbmActiveSamples, __ATOMIC_RELAXED),
            padGpuAverageBwState, padGpuAverageBwVotes,
            cacheStage, cacheCounts[0][0], cacheCounts[0][1], cacheCounts[0][2],
            cacheCounts[1][0], cacheCounts[1][1], cacheCounts[1][2],
            cacheStage ? padImportObserved[0] : 0, cacheStage ? padImportObserved[1] : 0,
            __atomic_load_n(&opd2404_import_read_snoops, __ATOMIC_ACQUIRE),
            __atomic_load_n(&opd2404_snooped_imports[0], __ATOMIC_RELAXED),
            __atomic_load_n(&opd2404_snooped_imports[1], __ATOMIC_RELAXED));
        if (bytes > 0 && static_cast<size_t>(bytes) < capacity)
            sample->textBytes += static_cast<uint32_t>(bytes);
        const size_t room = sizeof(sample->text) - sample->textBytes;
        const int memoryBytes = snprintf(sample->text + sample->textBytes, room,
            "OPD2404 A750 memory: live_mib=%u peak_mib=%u alloc_failed=%u alloc_status=%08x "
            "imports_kib=%u peak_imports_kib=%u import_failed=%llu import_status=%08x import_stage=%u import_bytes=%llu wc_skip=%llu cached_kib=%llu read_import_kib=%llu write_import_kib=%llu\n",
            native_adreno_bo_memory[4], native_adreno_bo_memory[5], native_adreno_bo_memory[2],
            native_adreno_bo_memory[3], native_adreno_import_memory[1], native_adreno_import_memory[2],
            static_cast<unsigned long long>(native_adreno_import_diag[1]), static_cast<unsigned>(native_adreno_import_diag[2]),
            static_cast<unsigned>(native_adreno_import_diag[3]), static_cast<unsigned long long>(native_adreno_import_diag[4]),
            static_cast<unsigned long long>(native_adreno_maint_kind[1][2]),
            static_cast<unsigned long long>(native_adreno_maint_kind[2][1]),
            static_cast<unsigned long long>(native_adreno_maint_kind[4][1]),
            static_cast<unsigned long long>(native_adreno_maint_kind[5][1]));
        if (memoryBytes > 0 && static_cast<size_t>(memoryBytes) < room) sample->textBytes += memoryBytes;
        if (native_legacy_formats) {
            // Indices follow GopFramebuffer's native_legacy_formats ABI.
            const volatile uint32_t *f = native_legacy_formats;
            const size_t room = sizeof(sample->text) - sample->textBytes;
            const int count = snprintf(sample->text + sample->textBytes, room,
                "OPD2404 A750 scanout-formats: bgra=%u compressed_bgra=%u rgba16f=%u "
                "refused=%u last_refused=%08x direct=%u gpu_offers=%u,%u cpu=%u,%u\n",
                f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9]);
            if (count > 0 && static_cast<size_t>(count) < room)
                sample->textBytes += static_cast<uint32_t>(count);
        }
        // Read the upstream cumulative job and submission counters at the same
        // cadence as presentation_time. The driver already maintains them.
        if (sample->sequence % 4 == 2) {
            const auto *j = native_adreno_job_time;
            const auto *u = native_adreno_submit_us;
            const uint64_t activity = __atomic_load_n(&padGpuObservedBusyMs, __ATOMIC_RELAXED);
            const size_t available = sizeof(sample->text) - sample->textBytes;
            const int bytes = snprintf(sample->text + sample->textBytes, available,
                "OPD2404 A750 job-time: timed=%u cp_stamped=%u over_8ms=%u over_16ms=%u over_33ms=%u over_100ms=%u observed_ms=%u busy_ms=%u\n"
                "OPD2404 A750 submit-time: count=%llu validate_us=%llu audit_us=%llu mappings_us=%llu log_us=%llu ring_us=%llu total_us=%llu pin_ro_bytes=%llu pin_rw_bytes=%llu\n",
                j[0], j[1], j[2], j[3], j[4], j[5], uint32_t(activity >> 32), uint32_t(activity),
                u[0], u[1], u[2], u[3], u[4], u[5], u[6],
                __atomic_load_n(&opd2404_read_clean_bytes[0], __ATOMIC_RELAXED),
                __atomic_load_n(&opd2404_read_clean_bytes[1], __ATOMIC_RELAXED));
            if (bytes > 0 && static_cast<size_t>(bytes) < available)
                sample->textBytes += static_cast<uint32_t>(bytes);
        }
    }
#endif
    sample->textBytes += padCopyPanelRegisters(sample->text + sample->textBytes,
        sizeof(sample->text) - sample->textBytes);
    const uint64_t copyTicks = &native_legacy_copy_last ? native_legacy_copy_last : 0;
    const uint64_t frequency = PadGunyahWatchdog::frequency();
    if (copyTicks && frequency) {
        const size_t capacity = sizeof(sample->text) - sample->textBytes;
        const int bytes = snprintf(sample->text + sample->textBytes, capacity,
            "OPD2404 GOP copy: last_us=%llu parallel=%u inline_tail=%u\n",
            static_cast<unsigned long long>(copyTicks * 1000000 / frequency),
            opd2404_pack_workers ? __atomic_load_n(&opd2404_pack_workers[0], __ATOMIC_RELAXED) : 0,
            opd2404_pack_workers ? __atomic_load_n(&opd2404_pack_workers[1], __ATOMIC_RELAXED) : 0);
        if (bytes > 0 && static_cast<size_t>(bytes) < capacity)
            sample->textBytes += bytes;
    }
    if (opd2404_framebuffer_mode_report)
        sample->textBytes += opd2404_framebuffer_mode_report(sample->text + sample->textBytes,
            sizeof(sample->text) - sample->textBytes);
    sample->textBytes += opd2404_copy_display_wait_samples(sample->text + sample->textBytes,
        sizeof(sample->text) - sample->textBytes);
    const int a750Status = __atomic_load_n(&padA750Clocks.status, __ATOMIC_ACQUIRE);
    if (a750Status == 1 && sample->textBytes) {
        constexpr char pending[] = "OPD2404 A750 clocks: pending\n";
        if (sizeof(pending) <= sizeof(sample->text) - sample->textBytes) {
            memcpy(sample->text + sample->textBytes, pending, sizeof(pending));
            sample->textBytes += sizeof(pending) - 1;
        }
    } else if (a750Status && sample->textBytes) {
        const size_t capacity = sizeof(sample->text) - sample->textBytes;
        const int bytes = snprintf(sample->text + sample->textBytes, capacity,
            "OPD2404 A750 clocks: status=%d cfg_ahb=%08x memnoc_gfx=%08x snoc_dvm_gfx=%08x "
            "cx=%08x cx_hw=%08x gx=%08x ahb=%08x smmu_vote=%08x gmu=%08x\n",
            a750Status, padA750Clocks.cfg, padA750Clocks.memnoc, padA750Clocks.dvm,
            padA750Clocks.cx, padA750Clocks.cxHardware, padA750Clocks.gx, padA750Clocks.ahb,
            padA750Clocks.smmuVote, padA750Clocks.gmu);
        if (bytes > 0 && static_cast<size_t>(bytes) < capacity)
            sample->textBytes += static_cast<uint32_t>(bytes);
    }
    if (sample->textBytes) {
        const char *reports[] = {
            __atomic_load_n(&padA750RpmhReady, __ATOMIC_ACQUIRE) ? padA750RpmhReport : nullptr,
            __atomic_load_n(&padA750CxReady, __ATOMIC_ACQUIRE) ? padA750CxReport : nullptr,
            __atomic_load_n(&padA750SmmuClockReady, __ATOMIC_ACQUIRE) ? padA750SmmuClockReport : nullptr,
            __atomic_load_n(&padA750SmmuReady, __ATOMIC_ACQUIRE) ? padA750SmmuReport : nullptr,
            __atomic_load_n(&padA750DmaRoutesReady, __ATOMIC_ACQUIRE) ? padA750DmaRoutes : nullptr,
            __atomic_load_n(&padA750DmaBanksReady, __ATOMIC_ACQUIRE) ? padA750DmaBanks : nullptr,
            __atomic_load_n(&padA750GmuClockReady, __ATOMIC_ACQUIRE) ? padA750GmuClockReport : nullptr,
#if defined(XNU_PAD_A750_GMU_DMA)
            __atomic_load_n(&padA750GmuDmaReady, __ATOMIC_ACQUIRE) ? padA750GmuDmaReport : nullptr,
#endif
#if defined(XNU_PAD_A750_GMU_FIRMWARE)
            __atomic_load_n(&padA750GmuFirmwareReady, __ATOMIC_ACQUIRE) ? padA750GmuFirmwareReport : nullptr,
            __atomic_load_n(&padA750HfiReady, __ATOMIC_ACQUIRE) ? padA750HfiReport : nullptr,
            __atomic_load_n(&padA750GxReady, __ATOMIC_ACQUIRE) ? padA750GxReport : nullptr,
            __atomic_load_n(&padA750GpuDmaReady, __ATOMIC_ACQUIRE) ? padA750GpuDmaReport : nullptr,
            __atomic_load_n(&padA750CpReady, __ATOMIC_ACQUIRE) ? padA750CpReport : nullptr,
            __atomic_load_n(&padA750ZapReady, __ATOMIC_ACQUIRE) ? padA750ZapReport : nullptr,
            __atomic_load_n(&padA750BoReady, __ATOMIC_ACQUIRE) ? padA750BoReport : nullptr,
#if defined(XNU_PAD_A750_CLIENT_VM)
            __atomic_load_n(&padA750ClientVmReady, __ATOMIC_ACQUIRE) ? padA750ClientVmReport : nullptr,
#endif
#if defined(XNU_PAD_A750_GRAPHICS)
            __atomic_load_n(&padA750GraphicsReady, __ATOMIC_ACQUIRE) ? padA750GraphicsReport : nullptr,
#endif
#endif
        };
        for (const char *report : reports) {
            if (!report)
                continue;
            const size_t length = strlen(report);
            if (length <= sizeof(sample->text) - sample->textBytes) {
                memcpy(sample->text + sample->textBytes, report, length);
                sample->textBytes += static_cast<uint32_t>(length);
            }
        }
    }
#if defined(XNU_PAD_A750_GMU_DMA)
    const unsigned dmaPhase = __atomic_load_n(&padA750GmuDmaPhase, __ATOMIC_ACQUIRE);
    if (dmaPhase && sample->textBytes) {
        const size_t capacity = sizeof(sample->text) - sample->textBytes;
        const int bytes = snprintf(sample->text + sample->textBytes, capacity,
            "OPD2404 A750 GMU-DMA-phase: step=%u gfsr=%08x fsr=%08x\n", dmaPhase,
            __atomic_load_n(&padA750SmmuGlobalFault, __ATOMIC_ACQUIRE),
            __atomic_load_n(&padA750SmmuContextFault, __ATOMIC_ACQUIRE));
        if (bytes > 0 && static_cast<size_t>(bytes) < capacity)
            sample->textBytes += static_cast<uint32_t>(bytes);
    }
#endif
#if defined(XNU_PAD_A750_GMU_FIRMWARE)
    const unsigned cpPhase = __atomic_load_n(&padA750CpPhase, __ATOMIC_ACQUIRE);
    if (cpPhase && sample->textBytes) {
        const size_t capacity = sizeof(sample->text) - sample->textBytes;
        const int bytes = snprintf(sample->text + sample->textBytes, capacity,
            "OPD2404 A750 CP-phase: step=%u cgc=%08x fsr=%08x clocks=%08x,%08x scm=%d,%d,%u,%d\n", cpPhase,
            __atomic_load_n(&padA750CpCgcStatus, __ATOMIC_RELAXED),
            __atomic_load_n(&padA750GpuContextFault, __ATOMIC_ACQUIRE),
            cpPhase >= 2 ? padA750CpGxClock : 0, cpPhase >= 2 ? padA750CpGxGmuClock : 0,
            cpPhase >= 2 ? padA750CpScmInit : 0, cpPhase >= 2 ? padA750CpScmAvailability : 0,
            cpPhase >= 2 ? padA750CpScmApertureSupported : 0, cpPhase >= 2 ? padA750CpScmAperture : 0);
        if (bytes > 0 && static_cast<size_t>(bytes) < capacity)
            sample->textBytes += static_cast<uint32_t>(bytes);
    }
#endif
    if (!messages || messages->msg_magic != MSG_MAGIC || !messages->msg_bufc)
        return;
    const int size = messages->msg_size;
    const int next = __atomic_load_n(&messages->msg_bufx, __ATOMIC_RELAXED);
    if (size <= 0 || size > MAX_MSG_BSIZE || next < 0 || next >= size)
        return;
    const int capacity = static_cast<int>(sizeof(sample->text) - sample->textBytes);
    const int first = size > capacity ? size - capacity : 0;
    for (int i = first; i < size; ++i) {
        const char value = messages->msg_bufc[(next + i) % size];
        if (value)
            sample->text[sample->textBytes++] = value;
    }
}

// Last completed display transaction step. This sector is separate from
// the panic and GPU hang records. Only explicitly traced operations call
// this routine, serialized on the display workloop.
extern "C" void native_ufs_dpu_step(unsigned step, unsigned hz, unsigned frame, unsigned line,
                                    unsigned pending, unsigned irq, unsigned fsr)
{
    const uint64_t token = __atomic_load_n(&padTraceToken, __ATOMIC_ACQUIRE);
    if (!token || !padTraceFirst || !gHost.ready || gHostPanic || gSlotCount<2) return;
    static PadBootTraceSample sample;
    memset(&sample,0,sizeof(sample));
    memcpy(sample.magic,"PADBTDPU",8);
    sample.token=token;
    sample.sequence=kPadDpuSector;
    sample.displayStage=step;
    sample.ufsStep=native_ufs_root_step;
    snprintf(sample.text,sizeof(sample.text),
             "step=%u hz=%u frame=%u line=%u pending=%#x irq=%#x fsr=%#x\n",
             step,hz,frame,line,pending,irq,fsr);
    sample.textBytes=uint32_t(strlen(sample.text));
    (void)hostWrite4k(0,padTraceFirst+kPadDpuSector,1,&sample,true);
}

static bool padSampleBootTrace(PadBootTraceSample *sample, uint32_t sequence, uint64_t elapsedMs = 0)
{
    sample->sequence = sequence;
    sample->displayStage = &native_legacy_stage ? native_legacy_stage : 0;
    sample->ufsStep = native_ufs_root_step;
    padCopyBootMessages(sample, elapsedMs);
    return padTraceFirst && hostWrite4k(0, padTraceFirst + sequence, 1, sample, true) == kIOReturnSuccess;
}

struct PadDesktopCapture {
    size_t savedPixels;
    uint32_t firstUnlockedFrame;
    unsigned captureAtMs;
    bool watchingUnlocked, savedUnlocked;
};

static bool padWriteBootFrame(PadBootFrameChunk *chunk, uint16_t *pixels, uint64_t token,
    uint32_t sequence, uint32_t &lastFrame, bool resample, bool &hasNonBlackPixels,
    bool desktopRunning, uint64_t elapsedMs, PadDesktopCapture &desktop)
{
    uint32_t beforeFrame = 0;
    const int before = opd2404_capture_console_state ? opd2404_capture_console_state(&beforeFrame) : 0;
    if (before != 2) desktop.watchingUnlocked = false;
    else if (!desktop.watchingUnlocked) {
        desktop.firstUnlockedFrame = beforeFrame;
        desktop.watchingUnlocked = true;
    }
    uint16_t height = 0;
    uint32_t frame = resample ? 0 : lastFrame;
    if (!opd2404_capture_scanout(pixels, kPadFrameCapacity, kPadFrameWidth, &height, &frame))
        return false;
    uint32_t afterFrame = 0;
    const int after = opd2404_capture_console_state ? opd2404_capture_console_state(&afterFrame) : 0;
    const int state = before == after ? after : 0;
    if (after != 2) desktop.watchingUnlocked = false;
    const bool presentedAfterUnlock = desktopRunning && state == 2 && desktop.watchingUnlocked &&
        static_cast<int32_t>(frame - desktop.firstUnlockedFrame) > 0;
    const size_t pixelCount = static_cast<size_t>(kPadFrameWidth) * height;
    size_t litPixels = 0;
    for (size_t index = 0; index < pixelCount; ++index)
        litPixels += pixels[index] != 0;
    hasNonBlackPixels = litPixels != 0;
    // Preserve the first nonblank post-unlock presentation, even if an earlier
    // lock wallpaper occupied more pixels or the display later goes to sleep.
    const bool atRequestedTime = desktop.captureAtMs && elapsedMs >= desktop.captureAtMs &&
        presentedAfterUnlock && hasNonBlackPixels;
    const bool saveDesktop = atRequestedTime || (!desktop.savedUnlocked && desktopRunning &&
        (presentedAfterUnlock ? hasNonBlackPixels : litPixels > pixelCount / 100 &&
          (!desktop.savedPixels || litPixels >= desktop.savedPixels * 2)));
    const size_t bytes = pixelCount * sizeof(*pixels);
    const uint16_t count = static_cast<uint16_t>((bytes + kPadFrameBlockBytes - 1) / kPadFrameBlockBytes);
    if (!count || count > kPadFrameBufferBytes / sizeof(*chunk)) return false;
    size_t consumed = 0;
    for (uint16_t index = 0; index < count; ++index) {
        auto &record = chunk[index];
        memcpy(record.magic, "PADBTFB2", sizeof(record.magic));
        record.token = token;
        record.generation = sequence;
        record.count = count;
        record.width = kPadFrameWidth;
        record.height = height;
        record.frame = frame;
        record.elapsedMs = elapsedMs;
        record.consoleState = state;
        record.presentedAfterUnlock = presentedAfterUnlock;
        const size_t remaining = bytes - consumed;
        const size_t length = remaining < kPadFrameBlockBytes ? remaining : kPadFrameBlockBytes;
        record.index = index;
        memcpy(record.pixels, reinterpret_cast<const uint8_t *>(pixels) + consumed, length);
        memset(record.pixels + length, 0, sizeof(record.pixels) - length);
        consumed += length;
    }
    // Each snapshot occupies contiguous 4 KiB records. Retain FUA and the generation
    // in every record so an incomplete transfer is rejected by the existing reader.
    auto writeFrame = [&](uint32_t sector) {
        if (!padTraceFirst || hostWrite4k(0, padTraceFirst + sector, count, chunk, true) != kIOReturnSuccess) return false;
        ++padFrameWrites;
        padFrameBlocks += count;
        return true;
    };
    if (!writeFrame(kPadFrameFirst) || (saveDesktop && !writeFrame(kPadDesktopFrameFirst))) return false;
    ++padCapturedFrames;
    lastFrame = frame;
    if (saveDesktop) {
        if (atRequestedTime) desktop.captureAtMs = 0;
        desktop.savedPixels = litPixels;
        desktop.savedUnlocked = presentedAfterUnlock;
    }
    return true;
}

static void padWatchdogDumpAndReset(const char *reason, uint32_t gpuSub, uint32_t gpuDone, uint64_t wdtdAgeMs)
{
    // Stamp Layer 1 3s panic deadline AND shorten PMIC hardware watchdog to 10s FIRST
    // so even if hostWrite4k hangs on a wedged UFS/SMMU, reset is hardware-guaranteed.
    if (&armcpu_wdt_panic_cnt) {
        const uint64_t now = PadGunyahWatchdog::counter();
        uint64_t expected = 0;
        __atomic_compare_exchange_n(&armcpu_wdt_panic_cnt, &expected, now ? now : 1ULL, false,
            __ATOMIC_RELEASE, __ATOMIC_RELAXED);
    }
    opd2404_pmic_wdt_arm_emergency(10u);
    __atomic_store_n(&opd2404_watchdog_force_freeze, 1, __ATOMIC_RELEASE);
    if (!PadGunyahWatchdog::enabled()) {
        (void)PadGunyahWatchdog::call(0x86000008, 28000, 32000);
        (void)PadGunyahWatchdog::call(0x86000005, 3);
    }
    const uint64_t token = __atomic_load_n(&padTraceToken, __ATOMIC_ACQUIRE);
    if (token && gHost.ready && gSlotCount >= 2 &&
        !__atomic_exchange_n(&padPanicStarted, 1, __ATOMIC_RELAXED)) {
        auto &sample = padPanicSample;
        memset(&sample, 0, sizeof(sample));
        memcpy(sample.magic, "PADBTPAN", sizeof(sample.magic));
        sample.token = token;
        sample.sequence = kPadPanicSector;
        sample.displayStage = &native_legacy_stage ? native_legacy_stage : 0;
        sample.ufsStep = native_ufs_root_step;
        uint64_t uptimeMs = 0;
        absolutetime_to_nanoseconds(mach_absolute_time(), &uptimeMs);
        uptimeMs /= 1000000ULL;
        size_t used = snprintf(sample.text, sizeof(sample.text) - 512,
            "OPD2404 WATCHDOG RESET: reason=%s uptime_ms=%llu gpu_fence=%u:%u wdtd_ext=%u wdtd_age_ms=%llu "
            "wdtd_dis=%u refreshes=%u boot_stage=%d\n",
            reason ? reason : "unknown",
            static_cast<unsigned long long>(uptimeMs),
            gpuSub, gpuDone,
            __atomic_load_n(&opd2404_watchdog_extend_count, __ATOMIC_RELAXED),
            static_cast<unsigned long long>(wdtdAgeMs),
            __atomic_load_n(&opd2404_watchdog_disable_count, __ATOMIC_RELAXED),
            __atomic_load_n(&padWatchdogRefreshes, __ATOMIC_RELAXED),
            __atomic_load_n(&opd2404_watchdog_boot_stage, __ATOMIC_RELAXED));
        if (used < sizeof(sample.text)) {
            used += padAppendGpuAndWdtDiag(sample.text + used, sizeof(sample.text) - used);
        }
        sample.textBytes = static_cast<uint32_t>(strnlen(sample.text, sizeof(sample.text)));
        if (padTraceFirst) {
            gHostPanic = true;
            hostWrite4k(0, padTraceFirst + kPadPanicSector, 1, &sample, true);
        }
    }
    padSafeEmergencyReset(0u, false);
}

extern "C" int opd2404_watchdog_arm_sec(int seconds)
{
    const uint64_t freq = PadGunyahWatchdog::frequency();
    if (!freq || freq > UINT32_MAX) return -1;
    if (seconds <= 0) {
        __atomic_store_n(&padWatchdogArmDeadline, 0ULL, __ATOMIC_RELEASE);
        if (&armcpu_wdt_arm_deadline) __atomic_store_n(&armcpu_wdt_arm_deadline, 0ULL, __ATOMIC_RELEASE);
        // Keep armcpu_wdt_cpu0_check permanently active so CPU 0 IRQ lockups are
        // still caught by secondary cores even when the userspace deadman is disarmed.
        return 0;
    }
    if (seconds < 10) seconds = 10;
    if (seconds > 600) seconds = 600;
    const uint64_t dl = PadGunyahWatchdog::counter() + static_cast<uint64_t>(seconds) * freq;
    __atomic_store_n(&padWatchdogArmDeadline, dl, __ATOMIC_RELEASE);
    // Give Layer 3 a 6-second head start to persist PADBTPAN before Layer 1 forces reset.
    if (&armcpu_wdt_arm_deadline) __atomic_store_n(&armcpu_wdt_arm_deadline, dl + 6ULL * freq, __ATOMIC_RELEASE);
    if (&armcpu_wdt_cpu0_check) __atomic_store_n(&armcpu_wdt_cpu0_check, 1u, __ATOMIC_RELEASE);
    return 0;
}

extern "C" void opd2404_wdt_sleep_tick(void)
{
    // IRQ-safe pet of both Layer 0 (PMK8550 40s PMIC WDT) and Layer 2 (Gunyah 28s WDT).
    if (__atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE) == 1) {
        if (padPmicSpmiAcquire(true)) {
            if (padPmicSpmiWrite8Raw(kPmicRegWdPet, 0x01u)) {
                __atomic_add_fetch(&gPmicWdtPets, 1u, __ATOMIC_RELAXED);
            }
            padPmicSpmiRelease();
        }
    }
    if (PadGunyahWatchdog::refresh()) {
        __atomic_add_fetch(&padWatchdogRefreshes, 1, __ATOMIC_RELAXED);
    }
}

extern "C" void opd2404_wdt_sleep_prepare(void)
{
    if (&armcpu_wdt_armed) __atomic_store_n(&armcpu_wdt_armed, 0u, __ATOMIC_RELEASE);
    if (&armcpu_wdt_cpu0_check) __atomic_store_n(&armcpu_wdt_cpu0_check, 0u, __ATOMIC_RELEASE);
    // Pause Gunyah 28s hypervisor WDT and PMK8550 40s PMIC hardware WDT across deep sleep
    // so the SoC can stay in true zero-wakeup CXSD/AOSD sleep indefinitely.
    (void)PadGunyahWatchdog::call(0x86000005, 2); // disable Gunyah WDT during sleep
    if (__atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE) == 1) {
        if (padPmicSpmiAcquire(true)) {
            (void)padPmicWdtProgramSplitRaw(20u, 20u, kPmicWdResetHard, false);
            padPmicSpmiRelease();
        }
    }
}

extern "C" void opd2404_wdt_sleep_resume(void)
{
    // Re-enable Gunyah 28s/32s WDT and PMK8550 20s/20s PMIC hardware WDT immediately on wake.
    (void)PadGunyahWatchdog::call(0x86000008, 28000, 32000);
    (void)PadGunyahWatchdog::call(0x86000005, 3);
    (void)PadGunyahWatchdog::refresh();
    if (__atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE) == 1) {
        if (padPmicSpmiAcquire(true)) {
            (void)padPmicWdtProgramSplitRaw(20u, 20u, kPmicWdResetHard, true);
            padPmicSpmiRelease();
        }
    }
    const uint64_t now = PadGunyahWatchdog::counter();
    if (&armcpu_wdt_last_pet_cnt) __atomic_store_n(&armcpu_wdt_last_pet_cnt, now, __ATOMIC_RELEASE);
    if (&armcpu_wdt_cpu0_cnt) __atomic_store_n(&armcpu_wdt_cpu0_cnt, now, __ATOMIC_RELEASE);
    if (&armcpu_wdt_core_cnt) {
        for (unsigned c = 0; c < 8u; ++c) {
            __atomic_store_n(&armcpu_wdt_core_cnt[c], now, __ATOMIC_RELEASE);
        }
    }
    if (&armcpu_wdt_cpu0_check) __atomic_store_n(&armcpu_wdt_cpu0_check, 1u, __ATOMIC_RELEASE);
    if (&armcpu_wdt_armed) __atomic_store_n(&armcpu_wdt_armed, 1u, __ATOMIC_RELEASE);
}

extern "C" int opd2404_watchdog_trigger_test(int mode)
{
    if (mode == 1) {
        // Test 1: Stop all petting and disarm Layer 1 timer WDT so Gunyah 28s Bark IRQ
        // (and 40s PMIC hardware WDT fallback) triggers clean reset back to Android.
        if (&armcpu_wdt_armed) __atomic_store_n(&armcpu_wdt_armed, 0u, __ATOMIC_RELEASE);
        if (&armcpu_wdt_cpu0_check) __atomic_store_n(&armcpu_wdt_cpu0_check, 0u, __ATOMIC_RELEASE);
        if (!PadGunyahWatchdog::enabled()) {
            (void)PadGunyahWatchdog::call(0x86000008, 28000, 32000);
            (void)PadGunyahWatchdog::call(0x86000005, 3);
        }
        __atomic_store_n(&opd2404_watchdog_force_freeze, 1, __ATOMIC_RELEASE);
        return 0;
    }
    if (mode == 2) {
        // Test 2: Exercise PADBTPAN diagnostic flush + unified single-CPU reset.
        __atomic_store_n(&opd2404_watchdog_force_freeze, 2, __ATOMIC_RELEASE);
        return 0;
    }
    if (mode == 3) {
        // Test 3: Stop petting while keeping Layer 1 Per-CPU Timer IRQ WDT armed -> safe single-CPU reset in <=16s.
        __atomic_store_n(&opd2404_watchdog_force_freeze, 3, __ATOMIC_RELEASE);
        return 0;
    }
    if (mode == 4) {
        // Test 4: Pure external PMK8550 PMIC hardware watchdog test!
        // Disarm Layer 1 and disable Gunyah WDT, shorten PMIC WDT to 10s (S1=5, S2=5) HARD_RESET,
        // and stop petting -> verifies physical PMIC silicon hard-resets the board in 10s.
        if (__atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE) != 1) return -19;
        if (&armcpu_wdt_armed) __atomic_store_n(&armcpu_wdt_armed, 0u, __ATOMIC_RELEASE);
        if (&armcpu_wdt_cpu0_check) __atomic_store_n(&armcpu_wdt_cpu0_check, 0u, __ATOMIC_RELEASE);
        (void)PadGunyahWatchdog::call(0x86000005, 2); // disable Gunyah WDT
        opd2404_pmic_wdt_arm_emergency(10u);
        __atomic_store_n(&opd2404_watchdog_force_freeze, 4, __ATOMIC_RELEASE);
        return 0;
    }
    if (mode == 5) {
        // Test 5: Non-destructive 3s S1 bark verification on PMK8550 PON_PBS!
        // Programs S1=3s, S2=60s and pauses PMIC petting for 7s while keeping Gunyah WDT
        // and Layer 1 armed. Reading hw.opd2404_watchdog_status at t=4..6s observes
        // rt_sts/lat_sts bit 3 (0x08) assert without rebooting, then auto-restores 20/20s!
        if (__atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE) != 1) return -19;
        const uint64_t freq = PadGunyahWatchdog::frequency();
        if (!freq) return -19;
        if (!padPmicSpmiAcquire(false)) return -16;
        const bool ok = padPmicWdtProgramSplitRaw(3u, 60u, kPmicWdResetHard, true);
        padPmicSpmiRelease();
        if (!ok) return -5;
        __atomic_store_n(&gPmicWdtPausePetUntil, PadGunyahWatchdog::counter() + 7ULL * freq, __ATOMIC_RELEASE);
        __atomic_store_n(&gPmicWdtRestoreDefault, 1u, __ATOMIC_RELEASE);
        return 0;
    }
    return -22;
}

extern "C" unsigned opd2404_watchdog_report(char *out, size_t cap)
{
    if (!out || cap < 64) return 0;
    if (__atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE) == 1 && padPmicSpmiAcquire(false)) {
        padPmicReadStateRaw();
        padPmicSpmiRelease();
    }
    const uint64_t freq = PadGunyahWatchdog::frequency();
    const uint64_t now = PadGunyahWatchdog::counter();
    const uint64_t lastExt = __atomic_load_n(&opd2404_watchdog_last_extend_tick, __ATOMIC_ACQUIRE);
    const uint64_t extAgeMs = (freq && lastExt && now >= lastExt) ? ((now - lastExt) * 1000ULL / freq) : 0ULL;
    const uint64_t armDl = __atomic_load_n(&padWatchdogArmDeadline, __ATOMIC_ACQUIRE);
    const uint64_t armLeftMs = (freq && armDl && armDl > now) ? ((armDl - now) * 1000ULL / freq) : 0ULL;
    const uint64_t cpu0Cnt = (&armcpu_wdt_cpu0_cnt) ? __atomic_load_n(&armcpu_wdt_cpu0_cnt, __ATOMIC_ACQUIRE) : 0ULL;
    const uint64_t cpu0AgeMs = (freq && cpu0Cnt && now >= cpu0Cnt) ? ((now - cpu0Cnt) * 1000ULL / freq) : 0ULL;
    uint32_t gpuSub = 0, gpuDone = 0;
    const char *source="unavailable";
#if defined(XNU_PAD_A750_GRAPHICS)
    if (__atomic_load_n(&padA750GraphicsReady, __ATOMIC_ACQUIRE)) {
        uint32_t sequence=0;
        if (native_adreno_fences(&gpuSub,&gpuDone)) source="hardware";
        else if (&opd2404_gpu_progress && opd2404_gpu_progress.read(sequence,gpuSub,gpuDone))
            source="scheduler";
    }
#endif
    return static_cast<unsigned>(snprintf(out, cap,
        "enabled=%u pmic_wdt=%d(apid=%d,own=%d,ts=%02x:%02x,init=%u/%u/%02x/%02x/%02x/%02x:%02x,cur=%u/%u/%02x/%02x,ie=%02x,rt=%02x,lat=%02x,psh=%02x:%02x,pets=%u,err=%u) "
        "sdi=%d(fn=%llx,res=%llx) bark_irq=%u bark_core=%u bark_router=%llx timer_wdt=%u cpu0_chk=%u cpu0_age_ms=%llu "
        "dload_scm=%d imem=%x->%x tcsr=%x->%x(rc=%d) refreshes=%u wdtd_ext=%u wdtd_dis=%u wdtd_age_ms=%llu "
        "gpu_fence=%u:%u gpu_source=%s gpu_stall_ticks=%u gpu_lock_ticks=%u gpu_busy_samples=%u gpu_checks=%u arm_left_ms=%llu force=%d boot_stage=%d\n",
        PadGunyahWatchdog::enabled() ? 1u : 0u,
        __atomic_load_n(&gPmicWdtStage, __ATOMIC_ACQUIRE),
        gPmicWdtApid, gPmicWdtOwner, gPmicWdtType, gPmicWdtSubtype,
        gPmicWdtInitS1, gPmicWdtInitS2, gPmicWdtInitCtl, gPmicWdtInitEn,
        gPmicWdtInitIntEn, gPmicWdtInitPsHoldCtl, gPmicWdtInitPsHoldEn,
        gPmicWdtCurS1, gPmicWdtCurS2, gPmicWdtCurCtl, gPmicWdtCurEn,
        gPmicWdtCurIntEn, gPmicWdtCurRtSts, gPmicWdtCurLatSts,
        gPmicWdtCurPsHoldCtl, gPmicWdtCurPsHoldEn,
        __atomic_load_n(&gPmicWdtPets, __ATOMIC_RELAXED),
        __atomic_load_n(&gPmicWdtErrors, __ATOMIC_RELAXED),
        padWatchdogSdiRc,
        static_cast<unsigned long long>(padWatchdogSdiFn),
        static_cast<unsigned long long>(padWatchdogSdiRes),
        __atomic_load_n(&padWatchdogBarkAttached, __ATOMIC_RELAXED),
        __atomic_load_n(&padWatchdogBarkCore, __ATOMIC_RELAXED),
        static_cast<unsigned long long>(__atomic_load_n(&padWatchdogBarkRouter, __ATOMIC_RELAXED)),
        (&armcpu_wdt_armed ? __atomic_load_n(&armcpu_wdt_armed, __ATOMIC_RELAXED) : 0u),
        (&armcpu_wdt_cpu0_check ? __atomic_load_n(&armcpu_wdt_cpu0_check, __ATOMIC_RELAXED) : 0u),
        static_cast<unsigned long long>(cpu0AgeMs),
        padWatchdogScmDloadRc,
        padWatchdogImemBefore, padWatchdogImemAfter,
        padWatchdogTcsrBefore, padWatchdogTcsrAfter, padWatchdogTcsrRc,
        __atomic_load_n(&padWatchdogRefreshes, __ATOMIC_RELAXED),
        __atomic_load_n(&opd2404_watchdog_extend_count, __ATOMIC_RELAXED),
        __atomic_load_n(&opd2404_watchdog_disable_count, __ATOMIC_RELAXED),
        static_cast<unsigned long long>(extAgeMs),
        gpuSub, gpuDone, source,
        __atomic_load_n(&padWatchdogGpuStallTicks, __ATOMIC_RELAXED),
        __atomic_load_n(&padWatchdogGpuLockTicks, __ATOMIC_RELAXED),
        __atomic_load_n(&padWatchdogGpuBusySamples, __ATOMIC_RELAXED),
        __atomic_load_n(&padWatchdogGpuProgress, __ATOMIC_RELAXED),
        static_cast<unsigned long long>(armLeftMs),
        __atomic_load_n(&opd2404_watchdog_force_freeze, __ATOMIC_RELAXED),
        __atomic_load_n(&opd2404_watchdog_boot_stage, __ATOMIC_RELAXED)));
}

extern "C" int opd2404_wifi_is_up(void) __attribute__((weak_import));

static void padClearQcomDloadCookie()
{
    // 0. Disable Qualcomm SDI (Secure Debug Image) & watchdog debug via atomic FAST_CALL
    //    QCOM_SCM_SVC_BOOT (0x01), QCOM_SCM_BOOT_WDOG_DEBUG_PART (0x09), args=(1, 0),
    //    matching stock OPD2404 qcom_scm_disable_sdi() -> qcom_scm_call_atomic() bit-for-bit!
    //    NEVER latch a STD_CALL (0x42000109) because calling it with IRQs disabled hangs EL3.
    static constexpr uint64_t kSdiFns[] = {
        0xc2000109ULL, // FAST_CALL | SMC_64 | SIP (exact stock qcom_scm_disable_sdi)
        0x82000109ULL, // FAST_CALL | SMC_32 | SIP
    };
    padWatchdogSdiRc = -1;
    padWatchdogSdiFn = 0;
    padWatchdogSdiRes = 0;
    for (uint64_t fn : kSdiFns) {
        auto sdi = padScmCall(fn, 2, 1, 0);
        padWatchdogSdiRc = static_cast<int32_t>(sdi.transport);
        padWatchdogSdiRes = sdi.result;
        if (sdi.transport == 0) {
            __atomic_store_n(&padWatchdogSdiFn, fn, __ATOMIC_RELEASE);
            break;
        }
    }

    // 1. Disable TZ/QSEE download/minidump state via QCOM_SCM_SVC_BOOT (0x01)
    //    QCOM_SCM_BOOT_SET_DLOAD_MODE (0x10) -> args=(0 = QCOM_DOWNLOAD_NODUMP, 0).
    constexpr uint64_t kQcomScmBootSetDloadFast = 0xc2000110ULL;
    auto bootDload = padScmCall(kQcomScmBootSetDloadFast, 2, 0, 0);
    padWatchdogScmDloadRc = static_cast<int32_t>(bootDload.transport);

    // 2. Clear TCSR_BOOT_MISC_DETECT (0x01fd9000) QCOM_DLOAD_MASK (bits 5:4).
    constexpr uint64_t kTcsrBootMiscDetect = 0x01fd9000ULL;
    constexpr uint64_t kQcomScmIoReadFast = 0xc2000501ULL;
    constexpr uint64_t kQcomScmIoWriteFast = 0xc2000502ULL;
    constexpr uint64_t kQcomScmIoReadStd = 0x42000501ULL;
    constexpr uint64_t kQcomScmIoWriteStd = 0x42000502ULL;
    auto rd = padScmCall(kQcomScmIoReadFast, 1, kTcsrBootMiscDetect);
    bool useStd = false;
    if (rd.transport != 0) {
        rd = padScmCall(kQcomScmIoReadStd, 1, kTcsrBootMiscDetect);
        useStd = true;
    }
    padWatchdogTcsrRc = static_cast<int32_t>(rd.transport);
    if (rd.transport == 0) {
        const uint32_t before = static_cast<uint32_t>(rd.result);
        padWatchdogTcsrBefore = before;
        const uint32_t cleared = before & ~0x30u;
        if (cleared != before) {
            (void)padScmCall(useStd ? kQcomScmIoWriteStd : kQcomScmIoWriteFast, 2, kTcsrBootMiscDetect, cleared);
        }
        auto rd2 = padScmCall(useStd ? kQcomScmIoReadStd : kQcomScmIoReadFast, 1, kTcsrBootMiscDetect);
        padWatchdogTcsrAfter = (rd2.transport == 0) ? static_cast<uint32_t>(rd2.result) : 0xffffffffu;
    }

    // 3. Clear non-secure MSM IMEM dload_type@1c (0x1468001c) left as "mini" by Android.
    if (auto imem = padMapA750Mmio(0x14680000ULL, 0x1000, true)) {
        const uintptr_t base = imem->getVirtualAddress();
        const uint32_t before = read32(base, 0x1c);
        padWatchdogImemBefore = before;
        if (before != 0u && before != UINT32_MAX) {
            write32(base, 0x1c, 0u);
            __asm__ volatile("dsb sy" ::: "memory");
        }
        padWatchdogImemAfter = read32(base, 0x1c);
    }
}

static void padEnsureBarkCoreRoute(uint64_t now, uint64_t frequency)
{
    if (!__atomic_load_n(&padWatchdogBarkAttached, __ATOMIC_ACQUIRE) || !&armcpu_spi_route_core) {
        return;
    }
    const uint32_t curCore = __atomic_load_n(&padWatchdogBarkCore, __ATOMIC_RELAXED);
    bool needRoute = (curCore == 0);
    uint32_t preferred = 1u;
    if (!needRoute && frequency && &armcpu_wdt_core_cnt && curCore < 8u) {
        const uint64_t coreCnt = __atomic_load_n(&armcpu_wdt_core_cnt[curCore], __ATOMIC_ACQUIRE);
        if (coreCnt && now > coreCnt && (now - coreCnt) >= 8ULL * frequency) {
            needRoute = true;
            for (uint32_t c = 1u; c < 8u; ++c) {
                if (c == curCore) continue;
                const uint64_t altCnt = __atomic_load_n(&armcpu_wdt_core_cnt[c], __ATOMIC_ACQUIRE);
                if (altCnt && now >= altCnt && (now - altCnt) < 8ULL * frequency) {
                    preferred = c;
                    break;
                }
            }
        }
    }
    if (needRoute && __atomic_load_n(&armcpu_smp_running, __ATOMIC_ACQUIRE) > 0) {
        uint64_t router = 0;
        uint32_t chosen = 0;
        if (armcpu_spi_route_core(32u, preferred, 0x40u, &router, &chosen) == kIOReturnSuccess) {
            __atomic_store_n(&padWatchdogBarkRouter, router, __ATOMIC_RELEASE);
            __atomic_store_n(&padWatchdogBarkCore, chosen, __ATOMIC_RELEASE);
        }
    }
}

static void padRefreshBootWatchdog(void *, wait_result_t)
{
    // Layer 0.5: Disable Qualcomm SDI & clear SCM/TCSR/IMEM DLOAD & minidump flags.
    padClearQcomDloadCookie();
    // Layer 0: Arm physical external PMK8550 PMIC hardware watchdog (40s HARD_RESET)
    // over SPMI Arbiter v7 so even a total SoC/Gunyah/TZ/NoC lockup hard-resets cleanly.
    padPmicWdtInit(kPmicWdDefaultSec);
    // Layer 2: Attach Gunyah watchdog Bark IRQ (GIC SPI 0 = INTID 32, level-high)
    // and route it to a dedicated secondary core (CPU 1, MPIDR 0x100, priority 0x40)
    // because Gunyah vGICD ignores 1-of-N (IRM bit 31) and peripheral IRQs all hit CPU 0.
    if (&armcpu_spi_attach && &armcpu_spi_mask) {
        if (armcpu_spi_attach(32u, false, padWatchdogBarkIrq, nullptr, nullptr, &padWatchdogBarkRouter) == kIOReturnSuccess) {
            if (&armcpu_spi_route_core) {
                uint32_t chosen = 0;
                (void)armcpu_spi_route_core(32u, 1u, 0x40u, &padWatchdogBarkRouter, &chosen);
                __atomic_store_n(&padWatchdogBarkCore, chosen, __ATOMIC_RELEASE);
            } else if (&armcpu_spi_set_1ofn) {
                (void)armcpu_spi_set_1ofn(32u, &padWatchdogBarkRouter);
            }
            (void)armcpu_spi_mask(32u, false);
            __atomic_store_n(&padWatchdogBarkAttached, 1u, __ATOMIC_RELEASE);
        }
    }
    const unsigned window = PadGunyahWatchdog::diagnosticWindowSeconds();
    const uint64_t frequency = PadGunyahWatchdog::frequency();
    const bool keepForever = PadGunyahWatchdog::desktopKeepaliveRequested();
    unsigned wdtCpu0Enable = 1u;
    (void)PE_parse_boot_argn("opd2404-wdt-cpu0", &wdtCpu0Enable, sizeof(wdtCpu0Enable));
    // Layer 1: Arm per-CPU hardware timer IRQ watchdog on all 8 CPUs.
    if (frequency && frequency <= UINT32_MAX && &armcpu_wdt_freq && &armcpu_wdt_last_pet_cnt && &armcpu_wdt_armed) {
        const uint64_t initCnt = PadGunyahWatchdog::counter();
        __atomic_store_n(&armcpu_wdt_freq, static_cast<uint32_t>(frequency), __ATOMIC_RELEASE);
        __atomic_store_n(&armcpu_wdt_last_pet_cnt, initCnt, __ATOMIC_RELEASE);
        if (&armcpu_wdt_cpu0_cnt) {
            __atomic_store_n(&armcpu_wdt_cpu0_cnt, initCnt, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&armcpu_wdt_armed, 1u, __ATOMIC_RELEASE);
    }
    if ((window || keepForever) && frequency && frequency <= UINT32_MAX) {
        const uint64_t deadline = PadGunyahWatchdog::counter() + window * frequency;
        while (keepForever || PadGunyahWatchdog::counter() < deadline ||
            __atomic_load_n(&padDesktopKeepalive, __ATOMIC_ACQUIRE)) {
            const int forceMode = __atomic_load_n(&opd2404_watchdog_force_freeze, __ATOMIC_ACQUIRE);
            if (forceMode == 1 || forceMode == 3 || forceMode == 4) {
                // Stop petting all watchdogs:
                //   mode=3: Layer 1 (16s single-CPU reset + 4s PMIC fallback)
                //   mode=1: Layer 2 Bark IRQ (28s + 40s PMIC fallback)
                //   mode=4: Layer 0 Pure external PMK8550 PMIC 10s HARD_RESET
                break;
            }
            if (forceMode == 2) {
                padWatchdogDumpAndReset("manual-hang-test", 0, 0, 0);
                break;
            }
            if (__atomic_load_n(&padPanicStarted, __ATOMIC_ACQUIRE)) {
                padSafeEmergencyReset(0u, false);
                break;
            }
            const uint64_t now = PadGunyahWatchdog::counter();
            padEnsureBarkCoreRoute(now, frequency);
            if (__atomic_load_n(&armcpu_smp_running, __ATOMIC_ACQUIRE) > 0) {
                if (wdtCpu0Enable != 0u && &armcpu_wdt_cpu0_check &&
                    __atomic_load_n(&armcpu_wdt_cpu0_check, __ATOMIC_RELAXED) == 0u) {
                    __atomic_store_n(&armcpu_wdt_cpu0_check, 1u, __ATOMIC_RELEASE);
                }
                // Ping CPU 0 and the dedicated Bark core every 4s so idle tickless CPUs
                // stamp their liveness counters while IRQ-masked lockups trip in 12s.
                if (&armcpu_wdt_ping_core) {
                    armcpu_wdt_ping_core(0u);
                    const uint32_t bc = __atomic_load_n(&padWatchdogBarkCore, __ATOMIC_RELAXED);
                    if (bc > 0u && bc < 8u) {
                        armcpu_wdt_ping_core(bc);
                    }
                }
            }
            // 1. Check userspace deadman timer if armed via hw.opd2404_watchdog_arm_sec
            const uint64_t armDl = __atomic_load_n(&padWatchdogArmDeadline, __ATOMIC_ACQUIRE);
            if (armDl && now >= armDl) {
                uint32_t s = 0, d = 0;
#if defined(XNU_PAD_A750_GRAPHICS)
                if (__atomic_load_n(&padA750GraphicsReady, __ATOMIC_ACQUIRE)) (void)native_adreno_fences(&s, &d);
#endif
                padWatchdogDumpAndReset("userspace-deadman-timeout", s, d, 0);
                break;
            }
            // 2. Check GPU fatal states, wedged hangcheck lock, and ring fence stalls
#if defined(XNU_PAD_A750_GRAPHICS)
            if (__atomic_load_n(&padA750GraphicsReady, __ATOMIC_ACQUIRE)) {
                uint32_t sub = 0, done = 0, detail[3] = {};
                const bool fenceValid = native_adreno_fences_detail(&sub, &done, detail);
                if (native_adreno_recovery[2] > 0u) {
                    padWatchdogDumpAndReset("gpu-restart-failed", sub, done, 0);
                    break;
                }
                if (!padA750HfiHealthy()) {
                    padWatchdogDumpAndReset("gpu-hfi-dead", sub, done, 0);
                    break;
                }
                if (__atomic_load_n(&padA750SmmuGlobalFault, __ATOMIC_ACQUIRE) != 0u) {
                    padWatchdogDumpAndReset("gpu-smmu-global-fault", sub, done, 0);
                    break;
                }
                if (__atomic_load_n(&padA750GpuIrqStormMasked, __ATOMIC_ACQUIRE) != 0u) {
                    padWatchdogDumpAndReset("gpu-irq-storm", sub, done, 0);
                    break;
                }
                const bool busy=!fenceValid && detail[2]==1u;
                uint32_t seen=__atomic_load_n(&padWatchdogGpuProgress,__ATOMIC_RELAXED);
                uint32_t issued=0,retired=0;
                const bool fresh=&opd2404_gpu_progress && opd2404_gpu_progress.read(seen,issued,retired);
                if (fresh) __atomic_store_n(&padWatchdogGpuProgress,seen,__ATOMIC_RELAXED);
                const uint32_t lockTicks=PadA750Progress::lockSamples(
                    __atomic_load_n(&padWatchdogGpuLockTicks,__ATOMIC_RELAXED),busy,fresh);
                __atomic_store_n(&padWatchdogGpuLockTicks,lockTicks,__ATOMIC_RELAXED);
                if (lockTicks>=4u) {
                    padWatchdogDumpAndReset("gpu-lock-wedged-16s",padWatchdogGpuLastSub,padWatchdogGpuLastDone,0);
                    break;
                }
                if (busy && fresh) {
                    __atomic_add_fetch(&padWatchdogGpuBusySamples,1u,__ATOMIC_RELAXED);
                    sub=issued;
                    done=retired;
                }
                if (!busy || fresh) {
                    if ((fenceValid || busy) && sub != done) {
                        if (done == padWatchdogGpuLastDone) {
                            const uint32_t ticks = __atomic_add_fetch(&padWatchdogGpuStallTicks, 1u, __ATOMIC_RELAXED);
                            if (ticks >= 5u) { // 5 * 4s = 20s continuous GPU fence hang
                                padWatchdogDumpAndReset("gpu-fence-stalled-20s", sub, done, 0);
                                break;
                            }
                        } else {
                            __atomic_store_n(&padWatchdogGpuStallTicks, 0u, __ATOMIC_RELAXED);
                        }
                        padWatchdogGpuLastDone = done;
                        padWatchdogGpuLastSub = sub;
                    } else {
                        __atomic_store_n(&padWatchdogGpuStallTicks, 0u, __ATOMIC_RELAXED);
                        padWatchdogGpuLastDone = done;
                        padWatchdogGpuLastSub = sub;
                    }
                }
            }
#endif
            // 3. Check macOS watchdogd userspace liveness (if watchdogd has started petting)
            const uint32_t extCnt = __atomic_load_n(&opd2404_watchdog_extend_count, __ATOMIC_ACQUIRE);
            const uint64_t lastExt = __atomic_load_n(&opd2404_watchdog_last_extend_tick, __ATOMIC_ACQUIRE);
            if (extCnt >= 2 && lastExt && now > lastExt) {
                const uint64_t ageMs = (now - lastExt) * 1000ULL / frequency;
                if (ageMs >= 35000ULL) {
                    uint32_t s = 0, d = 0;
#if defined(XNU_PAD_A750_GRAPHICS)
                    if (__atomic_load_n(&padA750GraphicsReady, __ATOMIC_ACQUIRE)) (void)native_adreno_fences(&s, &d);
#endif
                    padWatchdogDumpAndReset("watchdogd-stalled-35s", s, d, ageMs);
                    break;
                }
            }
            // 4. Check Wi-Fi link-loss recovery (only after Wi-Fi was previously UP, >= 60s continuously down)
            {
                static bool padWatchdogWifiEverUp = false;
                static uint32_t padWatchdogWifiDownTicks = 0;
                if (&opd2404_wifi_is_up) {
                    if (opd2404_wifi_is_up()) {
                        padWatchdogWifiEverUp = true;
                        padWatchdogWifiDownTicks = 0;
                    } else if (padWatchdogWifiEverUp) {
                        if (++padWatchdogWifiDownTicks >= 15) {
                            uint32_t s = 0, d = 0;
#if defined(XNU_PAD_A750_GRAPHICS)
                            if (__atomic_load_n(&padA750GraphicsReady, __ATOMIC_ACQUIRE)) (void)native_adreno_fences(&s, &d);
#endif
                            padWatchdogDumpAndReset("wifi-down-60s", s, d, padWatchdogWifiDownTicks * 4000ULL);
                            break;
                        }
                    }
                }
            }
            // 5. Check DPU unrecoverable panel/latch stall (awake only; >= 24s continuous stall
            //    or >= 12s after both padRestorePanel and padColdBringup failed)
            {
                const bool dispAsleep = (&opd2404_gop_asleep != nullptr) && opd2404_gop_asleep();
                if (!dispAsleep) {
                    static uint32_t padWatchdogDpuFailTicks = 0;
                    if (&opd2404_dpu_unrecovered_fail &&
                        __atomic_load_n(&opd2404_dpu_unrecovered_fail, __ATOMIC_ACQUIRE) != 0u) {
                        if (++padWatchdogDpuFailTicks >= 3u) { // 3 * 4s = 12s unrecovered panel/DPU fail
                            uint32_t s = 0, d = 0;
#if defined(XNU_PAD_A750_GRAPHICS)
                            if (__atomic_load_n(&padA750GraphicsReady, __ATOMIC_ACQUIRE)) (void)native_adreno_fences(&s, &d);
#endif
                            padWatchdogDumpAndReset("dpu-recovery-failed", s, d, padWatchdogDpuFailTicks * 4000ULL);
                            break;
                        }
                    } else {
                        padWatchdogDpuFailTicks = 0;
                    }
                    if (&opd2404_dpu_stuck_since_cnt) {
                        const uint64_t stuckSince = __atomic_load_n(&opd2404_dpu_stuck_since_cnt, __ATOMIC_ACQUIRE);
                        if (stuckSince && now > stuckSince) {
                            const uint64_t stuckMs = (now - stuckSince) * 1000ULL / frequency;
                            if (stuckMs >= 24000ULL) {
                                uint32_t s = 0, d = 0;
#if defined(XNU_PAD_A750_GRAPHICS)
                                if (__atomic_load_n(&padA750GraphicsReady, __ATOMIC_ACQUIRE)) (void)native_adreno_fences(&s, &d);
#endif
                                padWatchdogDumpAndReset("dpu-latch-stalled-24s", s, d, stuckMs);
                                break;
                            }
                        }
                    }
                }
            }

            // Pet Layer 0 external PMK8550 PMIC hardware watchdog every 4s
            // (unless temporarily paused by non-destructive mode=5 S1 bark check).
            {
                const uint64_t pauseUntil = __atomic_load_n(&gPmicWdtPausePetUntil, __ATOMIC_ACQUIRE);
                if (!pauseUntil || now >= pauseUntil) {
                    if (__atomic_exchange_n(&gPmicWdtRestoreDefault, 0u, __ATOMIC_ACQ_REL) != 0u) {
                        __atomic_store_n(&gPmicWdtPausePetUntil, 0ULL, __ATOMIC_RELEASE);
                        if (padPmicSpmiAcquire(false)) {
                            (void)padPmicWdtProgramRaw(kPmicWdDefaultSec, kPmicWdResetHard, true);
                            padPmicSpmiRelease();
                        }
                    } else {
                        (void)padPmicWdtPet();
                    }
                }
            }

            if (!PadGunyahWatchdog::enabled()) {
                (void)PadGunyahWatchdog::call(0x86000008, 28000, 32000);
                (void)PadGunyahWatchdog::call(0x86000005, 3);
            }
            if (PadGunyahWatchdog::refresh()) {
                __atomic_add_fetch(&padWatchdogRefreshes, 1, __ATOMIC_RELAXED);
                if (&armcpu_wdt_last_pet_cnt) {
                    __atomic_store_n(&armcpu_wdt_last_pet_cnt, PadGunyahWatchdog::counter(), __ATOMIC_RELEASE);
                }
            } else if (!keepForever) {
                break;
            }
            IOSleep(4000);
        }
    }
    thread_terminate(current_thread());
}

static void padWriteBootTrace(void *context, wait_result_t result)
{
    (void)result;
    auto *sample = static_cast<PadBootTraceSample *>(context);
    const unsigned window = PadGunyahWatchdog::diagnosticWindowSeconds();
    const bool stayInMacos = PadGunyahWatchdog::desktopKeepaliveRequested();
    const uint64_t frequency = PadGunyahWatchdog::frequency();
    const uint64_t start = PadGunyahWatchdog::counter();
    unsigned capture = 0;
    const bool captureEnabled = window && opd2404_capture_scanout &&
        PE_parse_boot_argn("opd2404-scanout-capture", &capture, sizeof(capture)) && capture == 1;
    auto *chunk = captureEnabled ? static_cast<PadBootFrameChunk *>(IOMalloc(kPadFrameBufferBytes)) : nullptr;
    auto *pixels = chunk ? static_cast<uint16_t *>(IOMalloc(kPadFrameCapacity)) : nullptr;
    const uint32_t lastSector = window ? kPadDpuSector - 1 : 160;
    const uint32_t last = stayInMacos ? lastSector - 1 : lastSector;
    // Preserve early startup detail and keep recording after the refresh
    // deadline without expanding the fixed UFS trace window.
    constexpr uint32_t earlySamples = 100;
    constexpr unsigned earlyIntervalMs = 250;
    const unsigned lateDurationMs = (window + 40) * 1000 - earlySamples * earlyIntervalMs;
    const unsigned lateInterval = window > 90
        ? lateDurationMs / (last - earlySamples) : 1000;
    uint32_t lastCapture = 0, lastFrame = 0;
    PadDesktopCapture desktop{};
    unsigned captureSecond = 0;
    if (PE_get_default("opd2404-capture-second", &captureSecond, sizeof(captureSecond)) && captureSecond <= window)
        desktop.captureAtMs = captureSecond * 1000;
    uint32_t sequence = 2;
    for (; sequence <= last; ++sequence) {
        IOSleep(window && sequence > earlySamples ? lateInterval : earlyIntervalMs);
        const uint64_t elapsed = PadGunyahWatchdog::counter() - start;
        if (!padSampleBootTrace(sample, sequence, frequency ? elapsed * 1000 / frequency : 0))
            break;
        // Read the framebuffer again near the end even if the compositor
        // submitted no new frame. The panel itself can still be dark.
        const bool lateSample = sequence >= last - 24;
        const uint32_t captureInterval = lateSample ? 3 : 24;
        const bool desktopRunning = opd2404_desktop_processes_running();
        uint32_t generation = 0;
        const bool timedCapture = pixels && desktop.captureAtMs && frequency &&
            elapsed * 1000 / frequency >= desktop.captureAtMs && opd2404_capture_console_state &&
            opd2404_capture_console_state(&generation) == 2 &&
            (!desktop.watchingUnlocked || generation != desktop.firstUnlockedFrame);
        // A requested desktop capture can only succeed after an unlocked presentation.
        // Keep the regular cadence for a locked or sleeping panel, including first light.
        const bool resample = (desktopRunning && timedCapture) ||
            (desktopRunning && !desktop.savedPixels && (!lastCapture || sequence >= lastCapture + captureInterval)) ||
            (lateSample && (last - sequence) % 8 == 0);
        bool hasNonBlackPixels = false;
        if (pixels && (resample || !lastCapture || sequence >= lastCapture + captureInterval) &&
            padWriteBootFrame(chunk, pixels, sample->token, sequence, lastFrame, resample, hasNonBlackPixels,
                              desktopRunning, frequency ? elapsed * 1000 / frequency : 0, desktop)) {
            lastCapture = sequence;
            if (stayInMacos && desktopRunning && hasNonBlackPixels)
                __atomic_store_n(&padDesktopKeepalive, true, __ATOMIC_RELEASE);
        }
    }
    // Once resident desktop is active, capture at most one post-window unlocked
    // snapshot and then exit instead of issuing FUA UFS writes every 5 seconds.
    while (stayInMacos && sequence > last && __atomic_load_n(&padDesktopKeepalive, __ATOMIC_ACQUIRE)) {
        const uint64_t elapsed = PadGunyahWatchdog::counter() - start;
        if (!padSampleBootTrace(sample, lastSector, frequency ? elapsed * 1000 / frequency : 0))
            break;
        bool hasNonBlackPixels = false;
        if (pixels && !desktop.savedUnlocked)
            padWriteBootFrame(chunk, pixels, sample->token, lastSector, lastFrame, false,
                              hasNonBlackPixels, opd2404_desktop_processes_running(),
                              frequency ? elapsed * 1000 / frequency : 0, desktop);
        if (desktop.savedUnlocked)
            break;
        IOSleep(30000);
    }
    if (pixels)
        IOFree(pixels, kPadFrameCapacity);
    if (chunk)
        IOFree(chunk, kPadFrameBufferBytes);
    IOFree(sample, sizeof(*sample));
    thread_terminate(current_thread());
}

static void padWatchDisplayWait(void *, wait_result_t)
{
    // User VM reads may wait for a page. Keep them off the trace writer and
    // watchdog refresh path.
    IOSleep(32000);
    const unsigned window = PadGunyahWatchdog::diagnosticWindowSeconds();
    unsigned capture = 0;
    PE_parse_boot_argn("opd2404-scanout-capture", &capture, sizeof(capture));
    if (capture || window > 90 || PadGunyahWatchdog::desktopKeepaliveRequested()) {
        for (unsigned elapsed = 32; elapsed < window + 25; elapsed += 16) {
            opd2404_display_wait_snapshot(true);
            IOSleep(16000);
        }
    } else if (!&native_legacy_copy_n || !native_legacy_copy_n) {
        opd2404_display_wait_snapshot(false);
        IOSleep(27500);
        if (!&native_legacy_copy_n || !native_legacy_copy_n)
            opd2404_display_wait_snapshot(false);
    }
    thread_terminate(current_thread());
}

static void padEnsureWatchdogStarted(void)
{
    if (!PadGunyahWatchdog::diagnosticWindowSeconds() &&
        !PadGunyahWatchdog::desktopKeepaliveRequested()) {
        return;
    }
    if (__atomic_exchange_n(&padWatchdogThreadsStarted, 1u, __ATOMIC_ACQ_REL) != 0u) {
        return;
    }
    thread_t thread = THREAD_NULL;
    if (kernel_thread_start(padRefreshBootWatchdog, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
    opd2404_start_watchdog_service();
}

extern "C" void native_ufs_pad_start_boot_trace(void)
{
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("opd2404-boot-trace", &enabled, sizeof(enabled)) || enabled != 1) {
        padEnsureWatchdogStarted();
        return;
    }
    if (!gStoreGeometry.valid || !gPadBootFirst || gPadBootLast < gPadBootFirst ||
        (gPadBootLast - gPadBootFirst + 1) != kPadBootBlocks) {
        padEnsureWatchdogStarted();
        return;
    }
    const uint64_t traceFirst = gPadBootLast + 1 - kPadTraceBlocks;

    pmap_paddr_t base, end;
    padOutsideEligibleBytes = 0;
    for (unsigned index = 0; arm_vm_outside_range(index, &base, &end); ++index)
        padOutsideEligibleBytes += end - base;

    auto *sample = static_cast<PadBootTraceSample *>(IOMallocZero(sizeof(PadBootTraceSample)));
    if (!sample) {
        padEnsureWatchdogStarted();
        return;
    }
    const auto *sector = reinterpret_cast<const uint8_t *>(sample);
    const bool fatLeavesTail = hostRead4k(0, gPadBootFirst, 1, sample) == kIOReturnSuccess &&
        sector[510] == 0x55 && sector[511] == 0xaa && sector[11] == 0 && sector[12] == 16 &&
        sector[19] == 0 && sector[20] == 0 && le32(sector + 32) != 0 &&
        le32(sector + 32) <= traceFirst - gPadBootFirst;
    const bool initialized = fatLeavesTail &&
        hostRead4k(0, traceFirst, 1, sample) == kIOReturnSuccess &&
        !memcmp(sample->magic, "PADBTINI", sizeof(sample->magic)) && sample->token;
    if (!initialized || !hostLogOpen(traceFirst + 1, kPadTraceBlocks - 1)) {
        IOFree(sample, sizeof(*sample));
        padEnsureWatchdogStarted();
        return;
    }

    padTraceFirst = traceFirst;
    __atomic_store_n(&padTraceToken, sample->token, __ATOMIC_RELEASE);
    memcpy(sample->magic, "PADBTR01", sizeof(sample->magic));
    unsigned gpuClocks = 0;
    const bool observeGpu = PE_parse_boot_argn("opd2404-a750-clock-observe", &gpuClocks, sizeof(gpuClocks))
        && gpuClocks == 1;
    if (observeGpu)
        __atomic_store_n(&padA750Clocks.status, 1, __ATOMIC_RELEASE);
    thread_t thread = THREAD_NULL;
    if ((PadGunyahWatchdog::diagnosticWindowSeconds() || PadGunyahWatchdog::desktopKeepaliveRequested()) &&
        __atomic_exchange_n(&padWatchdogThreadsStarted, 1u, __ATOMIC_ACQ_REL) == 0u) {
        if (kernel_thread_start(padRefreshBootWatchdog, nullptr, &thread) == KERN_SUCCESS)
            thread_deallocate(thread);
    }
    unsigned wifi = 0;
    if (PE_get_default("opd2404-wifi-pcie", &wifi, sizeof(wifi)) && (wifi >= 1 && wifi <= 4))
        padObserveWifiPcie();
    padSampleBootTrace(sample, 1);
    thread = THREAD_NULL;
    if (kernel_thread_start(padWriteBootTrace, sample, &thread) == KERN_SUCCESS)
        thread_deallocate(thread);
    else
        IOFree(sample, sizeof(*sample));
    opd2404_start_watchdog_service();
    if ((wifi >= 2 && wifi <= 4) && padWifiPcie.stage >= 1 &&
        kernel_thread_start(padWifiPowerThread, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    opd2404_touch_start();
#ifdef XNU_PAD_IRIS33
    opd2404_iris33_start(gHost.smmu);
#endif
    thread = THREAD_NULL;
    unsigned panelTrace = 0;
    if ((PE_get_default("opd2404-panel-register-trace", &panelTrace, sizeof(panelTrace)) ||
         PE_parse_boot_argn("opd2404-panel-register-trace", &panelTrace, sizeof(panelTrace))) &&
        panelTrace == 1 && kernel_thread_start(padWatchPanelRegisters, nullptr, &thread) == KERN_SUCCESS)
        thread_deallocate(thread);
    thread = THREAD_NULL;
    if (observeGpu) {
        if (kernel_thread_start(padObserveA750Clocks, nullptr, &thread) == KERN_SUCCESS)
            thread_deallocate(thread);
        else
            __atomic_store_n(&padA750Clocks.status, -3, __ATOMIC_RELEASE);
    }
    thread = THREAD_NULL;
    if (PadGunyahWatchdog::diagnosticWindowSeconds() &&
        kernel_thread_start(padWatchDisplayWait, nullptr, &thread) == KERN_SUCCESS)
        thread_deallocate(thread);
}
