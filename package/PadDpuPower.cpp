// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8650 (pineapple) MDSS/DPU 10.0 power, DISPCC clock/PLL/DVFS, DSI PHY/PLL,
// VBIF/QoS/CDP, and guarded hardware register dump shared by internal DSI and DP.
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/libkern.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

#include "PadDpuDsiPhy.h"
#include "PadDpuPanelData.h"
#include "PadDpuPower.h"
#include "PadRpmhVote.h"
#include "QcomRpmh.h"

extern "C" {
volatile int opd2404_dpu_qos_enable = 1;
volatile int opd2404_dpu_dvfs_enable = 1;
volatile int opd2404_dpu_deep_sleep_enable = 1;
volatile int opd2404_dpu_mdp_override_khz = 0;
}

namespace {

constexpr uint64_t kGccDispPhys = 0x00127000ull; // GCC_DISPLAY_BCR/CBCRs
constexpr uint64_t kDpuPhys     = 0x0ae00000ull; // MDSS + DPU 10.0 (0x84000)
constexpr uint64_t kDsi0Phys    = 0x0ae94000ull; // DSI_CTRL0 (0x400)
constexpr uint64_t kDsiPhy0Phys = 0x0ae95000ull; // DSI_PHY0 + PLL0 (0xa00)
constexpr uint64_t kDsi1Phys    = 0x0ae96000ull; // DSI_CTRL1 (0x400)
constexpr uint64_t kDsiPhy1Phys = 0x0ae97000ull; // DSI_PHY1 + PLL1 (0xa00)
constexpr uint64_t kVbifPhys    = 0x0aeb0000ull; // VBIF_RT (0x1074)
constexpr uint64_t kDispCcPhys  = 0x0af00000ull; // DISPCC (0x20000)
constexpr uint64_t kDispRscPhys = 0x0af20000ull; // DISP_RSCC (0x10000)
constexpr uint64_t kCmdDbPhys   = 0x81c60000ull; // AOP cmd-db (0x20000)
constexpr size_t   kCmdDbBytes  = 0x20000u;

constexpr uint32_t kXoKhz = 19200u;

// GCC_DISP offsets (gcc-pineapple.c, base 0x00127000)
constexpr uint32_t kGccDispAhb   = 0x04u;
constexpr uint32_t kGccDispHfAxi = 0x0cu;
constexpr uint32_t kGccDispXo    = 0x18u;

// DISPCC offsets (dispcc-pineapple.c, base 0x0af00000)
constexpr uint32_t kCcPll0          = 0x0000u;
constexpr uint32_t kCcPll1          = 0x1000u;
constexpr uint32_t kCcPclk0Cbcr     = 0x8004u;
constexpr uint32_t kCcPclk1Cbcr     = 0x8008u;
constexpr uint32_t kCcMdpCbcr       = 0x800cu;
constexpr uint32_t kCcMdpLutCbcr    = 0x8018u;
constexpr uint32_t kCcVsyncCbcr     = 0x8024u;
constexpr uint32_t kCcByte0Cbcr     = 0x8028u;
constexpr uint32_t kCcByte0IntfCbcr = 0x802cu;
constexpr uint32_t kCcByte1Cbcr     = 0x8030u;
constexpr uint32_t kCcByte1IntfCbcr = 0x8034u;
constexpr uint32_t kCcEsc0Cbcr      = 0x8038u;
constexpr uint32_t kCcEsc1Cbcr      = 0x803cu;
constexpr uint32_t kCcAhbCbcr       = 0x80a4u;
constexpr uint32_t kCcPclk0Rcg      = 0x80a8u;
constexpr uint32_t kCcPclk1Rcg      = 0x80c0u;
constexpr uint32_t kCcMdpRcg        = 0x80d8u;
constexpr uint32_t kCcVsyncRcg      = 0x80f0u;
constexpr uint32_t kCcByte0Rcg      = 0x8108u;
constexpr uint32_t kCcByte0Div      = 0x8120u;
constexpr uint32_t kCcByte1Rcg      = 0x8124u;
constexpr uint32_t kCcByte1Div      = 0x813cu;
constexpr uint32_t kCcEsc0Rcg       = 0x8140u;
constexpr uint32_t kCcEsc1Rcg       = 0x8158u;
constexpr uint32_t kCcAhbRcg        = 0x82e8u;
constexpr uint32_t kCcGdsc          = 0x9000u;
constexpr uint32_t kCcNonGdscAhb    = 0xc004u;
constexpr uint32_t kCcRsccVsync     = 0xc008u;
constexpr uint32_t kCcRsccAhb       = 0xc00cu;
constexpr uint32_t kCcXoCbcr        = 0xe054u;
constexpr uint32_t kCcSleepCbcr     = 0xe074u;
constexpr uint32_t kCcMiscCmd       = 0xf000u;

// SM8650 (pineapple) ftbl_disp_cc_mdss_mdp_clk_src OPPs (hid_div=3 -> src_div=5).
// Active 3000x2120 DSC scanout needs pclk0 = 208.65 MHz (254 Mpx/s/LM @ 144 Hz),
// so auto DVFS uses index >= 2 (325 MHz) while active; 150/200 are override-only.
struct MdpOpp {
    uint32_t mdpKhz;
    uint32_t vcoKhz;
    uint32_t corner;  // RPMh ARC corner (mmcx.lvl & mx.lvl)
    uint32_t mmKbps;  // MNOC MM0/MM1 peak kB/s
    uint32_t ddrKbps; // DDR MC0/SH0 display floor peak kB/s
};
constexpr unsigned kOppCount = 5u;
constexpr MdpOpp kOpps[kOppCount] = {
    {150000u,  450000u,  56u,  3000000u, 1500000u}, // LOW_SVS_D1
    {200000u,  600000u,  64u,  4000000u, 2000000u}, // LOW_SVS
    {325000u,  975000u, 128u,  6000000u, 2500000u}, // SVS (active floor)
    {402000u, 1206000u, 192u,  9000000u, 3000000u}, // SVS_L1
    {514000u, 1542000u, 256u, 12000000u, 4000000u}, // NOM
};
constexpr uint64_t kDownHysteresisNs = 150000000ull;

// VBIF_RT offsets (sde_hw_vbif.c)
constexpr uint32_t kVbifVersion       = 0x0000u;
constexpr uint32_t kVbifClkon         = 0x0004u;
constexpr uint32_t kVbifWrGather      = 0x00acu;
constexpr uint32_t kVbifInRdLim0      = 0x00b0u;
constexpr uint32_t kVbifInWrLim0      = 0x00c0u;
constexpr uint32_t kVbifMemtype0      = 0x0160u;
constexpr uint32_t kVbifMemtype1      = 0x0164u;
constexpr uint32_t kVbifAshared       = 0x0170u;
constexpr uint32_t kVbifAinnershared  = 0x0174u;
constexpr uint32_t kVbifXinPndErr     = 0x0190u;
constexpr uint32_t kVbifXinSrcErr     = 0x0194u;
constexpr uint32_t kVbifXinClrErr     = 0x019cu;
constexpr uint32_t kVbifQosRpRemap0   = 0x0550u;
constexpr uint32_t kVbifQosLvlRemap0  = 0x0590u;

// Pipe offsets relative to MDSS (0x0ae00000): VIG0..3, DMA0..5.
constexpr uint32_t kPipeOff[10] = {
    0x05000u, 0x07000u, 0x09000u, 0x0b000u,
    0x25000u, 0x27000u, 0x29000u, 0x2b000u, 0x2d000u, 0x2f000u,
};
constexpr uint32_t kWbOff[2] = { 0x65000u, 0x66000u };

struct MmioWin {
    IOMemoryMap *map;
    volatile uint32_t *va;
};

struct BootVbifSnap {
    bool valid;
    uint32_t version, clkon, wrGather;
    uint32_t rdLim[4], wrLim[4];
    uint32_t memtype[2], ashared, ainnershared;
    uint32_t pndErr, srcErr;
    uint32_t rpRemap[16], lvlRemap[16];
};

struct PipeQosSnap {
    bool valid;
    uint32_t fetchCfg, danger, safe, qosCtrl, creq0, creq1, cdp, clkCtrl;
};

struct RpmhHandles {
    bool probed;
    bool ready;
    Opd2404RpmhInfo mmcx, mx, mm0, mm1, sh0, mc0;
};

IOLock *gLock = nullptr;
bool gInited = false;
MmioWin gGcc{}, gDispCc{}, gDpu{}, gVbif{};
MmioWin gDsi[2]{}, gPhy[2]{};
BootVbifSnap gBootVbif{};
PipeQosSnap gBootVig0Qos{};
RpmhHandles gRpmh{};
pad_dpu::dsi::Snapshot gDsiSnap{};
bool gDsiSnapInited = false;
uint32_t gBootPclkCfg[2] = {0x100u, 0x100u};
uint32_t gBootByteCfg[2] = {0x201u, 0x201u};
uint32_t gBootByteDiv[2] = {1u, 1u};

uint32_t gVbifApplied = 0;
uint32_t gVbifCleared[2] = {};
uint32_t gPipeQosKey[10] = {};
uint32_t gPipeQosWrites = 0;
uint32_t gWbQosWrites = 0;
uint32_t gRefMask = 0;
uint32_t gRefEvents[2] = {}; // on, off
uint32_t gBootMdpKhz = 0;

int gCurOpp = -1;
int gRpmhOpp = -1;
uint32_t gLastOppKhz = 0;
uint64_t gDownSinceNs = 0;
uint32_t gDvfsStats[4] = {};  // switches, fails, rpmhOk, rpmhFail
uint32_t gSleepStats[4] = {}; // collapses, wakes, collapseTo, wakeTo
uint32_t gDsiStats[8] = {};   // on, off, fail, lastPllSt, dsi0St, dsi1St, dsi0Fifo, dsi1Fifo
volatile int gDpOwnsDma45 = 0;
Opd2404DpuRmReleaseFn gRmReleaseFn = nullptr;
bool gCollapsed = false;
bool gDsiPowered = true;
volatile uint32_t gDpuBusLiveFast = 1u;
volatile uint32_t gDsiLiveFast = 1u;

static inline uint32_t rd32(volatile uint32_t *base, uint32_t off) {
    return base[off / 4u];
}
static inline void wr32(volatile uint32_t *base, uint32_t off, uint32_t val) {
    base[off / 4u] = val;
}
static inline void dsb() {
    __asm__ volatile("dsb sy" ::: "memory");
}
static inline uint64_t nowNs() {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns;
}

static MmioWin mapWin(uint64_t phys, size_t size, IOOptionBits cache = kIOMapInhibitCache) {
    MmioWin w{};
    auto *desc = IOMemoryDescriptor::withPhysicalAddress(
        phys, size, static_cast<IODirection>(IOOptionBits(kIODirectionInOut) | IOOptionBits(kIOMemoryMapperNone)));
    if (!desc) return w;
    w.map = desc->createMappingInTask(kernel_task, 0, kIOMapAnywhere | cache);
    desc->release();
    if (w.map) w.va = reinterpret_cast<volatile uint32_t *>(w.map->getVirtualAddress());
    return w;
}

static void unmapWin(MmioWin &w) {
    if (w.map) {
        w.map->release();
        w.map = nullptr;
    }
    w.va = nullptr;
}

static void ensureLock() {
    if (__atomic_load_n(&gLock, __ATOMIC_ACQUIRE)) return;
    IOLock *l = IOLockAlloc();
    if (!l) return;
    IOLock *empty = nullptr;
    if (!__atomic_compare_exchange_n(&gLock, &empty, l, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED))
        IOLockFree(l);
}

static bool ensureDsiMapsLocked() {
    if (!gDsi[0].va) gDsi[0] = mapWin(kDsi0Phys, 0x400u);
    if (!gDsi[1].va) gDsi[1] = mapWin(kDsi1Phys, 0x400u);
    if (!gPhy[0].va) gPhy[0] = mapWin(kDsiPhy0Phys, 0x1000u);
    if (!gPhy[1].va) gPhy[1] = mapWin(kDsiPhy1Phys, 0x1000u);
    return gDsi[0].va && gDsi[1].va && gPhy[0].va && gPhy[1].va;
}

// CBCR is live if CLK_OFF (bit 31) is 0, or if ENABLE (bit 0) and HW_CTL (bit 1) are both set.
static inline bool cbcrLive(uint32_t v) {
    return v != UINT32_MAX && (!(v & (1u << 31)) || ((v & 1u) && (v & 2u)));
}

static bool gccDispAhbLive(volatile uint32_t *gcc) {
    if (!gcc) return false;
    const uint32_t ahb = rd32(gcc, kGccDispAhb);
    return ahb != UINT32_MAX && (ahb & 1u) && !((ahb & (1u << 31)) && !(ahb & 2u));
}

static bool mdssGdscLive(volatile uint32_t *cc) {
    if (!cc) return false;
    const uint32_t cfg = rd32(cc, kCcGdsc + 0x4u);
    return cfg != UINT32_MAX && (cfg & (3u << 15)) == (1u << 16);
}

static bool mdssAhbLive(volatile uint32_t *cc) {
    return cc && cbcrLive(rd32(cc, kCcAhbCbcr));
}

static bool rsccAhbLive(volatile uint32_t *cc) {
    return cc && cbcrLive(rd32(cc, kCcRsccAhb));
}

static bool busLiveUnlocked() {
    volatile uint32_t *gcc = __atomic_load_n(&gGcc.va, __ATOMIC_ACQUIRE);
    volatile uint32_t *cc = __atomic_load_n(&gDispCc.va, __ATOMIC_ACQUIRE);
    if (gcc && cc) {
        return gccDispAhbLive(gcc) && mdssGdscLive(cc) && mdssAhbLive(cc);
    }
    MmioWin tg = mapWin(kGccDispPhys, 0x1000u);
    if (!tg.va) return false;
    const bool gOk = gccDispAhbLive(tg.va);
    unmapWin(tg);
    if (!gOk) return false;
    MmioWin tc = mapWin(kDispCcPhys + 0x8000u, 0x2000u);
    if (!tc.va) return false;
    const bool gdsc = (rd32(tc.va, 0x1004u) & (3u << 15)) == (1u << 16);
    const bool ahb = cbcrLive(rd32(tc.va, 0x00a4u));
    unmapWin(tc);
    return gdsc && ahb;
}

static uint32_t readLucidOleKhz(volatile uint32_t *cc, uint32_t base, uint32_t *outEvenDiv = nullptr) {
    const uint32_t mode = rd32(cc, base + 0x00u);
    const uint32_t op = rd32(cc, base + 0x04u);
    const uint32_t lVal = rd32(cc, base + 0x10u) & 0xffu;
    const uint32_t alpha = rd32(cc, base + 0x14u) & 0xffffu;
    const uint32_t user = rd32(cc, base + 0x18u);
    if (outEvenDiv) {
        const uint32_t ed = (user >> 8) & 0xfu;
        *outEvenDiv = ed ? ed : 1u;
    }
    if (!(mode & (1u << 0)) || !(mode & (1u << 2)) || !(op & 1u) || !lVal) return 0u;
    const uint64_t num = uint64_t(kXoKhz) * ((uint64_t(lVal) << 16) + alpha);
    return static_cast<uint32_t>((num + 32768ull) >> 16);
}

static uint32_t readRcgKhz(uint32_t parentKhz, uint32_t cfg) {
    if (!parentKhz) return 0u;
    const uint32_t srcDiv = cfg & 0x1fu;
    if (srcDiv <= 1u) return parentKhz;
    return static_cast<uint32_t>((uint64_t(parentKhz) * 2ull + (srcDiv + 1u) / 2u) / (srcDiv + 1u));
}

static uint32_t readMdpKhzWithCc(volatile uint32_t *gcc, volatile uint32_t *cc) {
    if (!gccDispAhbLive(gcc) || !cc) return 0u;
    const uint32_t cfg = rd32(cc, kCcMdpRcg + 0x4u);
    const uint32_t sel = (cfg >> 8) & 0x7u;
    uint32_t parentKhz = 0u;
    uint32_t evenDiv = 1u;
    if (sel == 0u) parentKhz = kXoKhz;
    else if (sel == 1u) parentKhz = readLucidOleKhz(cc, kCcPll0);
    else if (sel == 4u) parentKhz = readLucidOleKhz(cc, kCcPll1);
    else if (sel == 6u) {
        const uint32_t vco = readLucidOleKhz(cc, kCcPll1, &evenDiv);
        parentKhz = evenDiv ? (vco / evenDiv) : vco;
    }
    return readRcgKhz(parentKhz, cfg);
}

static uint32_t readAhbKhzWithCc(volatile uint32_t *gcc, volatile uint32_t *cc) {
    if (!gccDispAhbLive(gcc) || !cc) return 0u;
    const uint32_t cfg = rd32(cc, kCcAhbRcg + 0x4u);
    const uint32_t sel = (cfg >> 8) & 0x7u;
    uint32_t parentKhz = 0u;
    if (sel == 0u) parentKhz = kXoKhz;
    else if (sel == 4u || sel == 1u) parentKhz = readLucidOleKhz(cc, kCcPll1);
    return readRcgKhz(parentKhz, cfg);
}

// Lucid OLE alpha PLL helpers (matches dispcc-pineapple.c & PadIrisClock.c).
static void pllConfigure(volatile uint32_t *cc, uint32_t pll, uint32_t vcoKhz) {
    const uint32_t lVal = vcoKhz / kXoKhz;
    const uint32_t rem = vcoKhz % kXoKhz;
    const uint32_t alpha = static_cast<uint32_t>((uint64_t(rem) << 16) / kXoKhz);
    wr32(cc, pll + 0x10u, lVal | (0x44u << 16) | (0x44u << 24));
    wr32(cc, pll + 0x14u, alpha);
    wr32(cc, pll + 0x20u, 0x20485699u); // CONFIG_CTL
    wr32(cc, pll + 0x24u, 0x00182261u); // CONFIG_CTL_U
    wr32(cc, pll + 0x28u, 0x82aa299cu); // CONFIG_CTL_U1
    wr32(cc, pll + 0x2cu, 0x00000000u); // TEST_CTL
    wr32(cc, pll + 0x30u, 0x00000003u); // TEST_CTL_U
    wr32(cc, pll + 0x34u, 0x00009000u); // TEST_CTL_U1
    wr32(cc, pll + 0x38u, 0x00000034u); // TEST_CTL_U2
    wr32(cc, pll + 0x1cu, 0x00000005u); // USER_CTL_U
    wr32(cc, pll + 0x00u, rd32(cc, pll + 0x00u) & ~1u); // OUTCTRL = 0
    wr32(cc, pll + 0x04u, 0u);                          // STANDBY
    wr32(cc, pll + 0x00u, rd32(cc, pll + 0x00u) | 4u);  // RESET_N = 1
    dsb();
}

static bool pllEnable(volatile uint32_t *cc, uint32_t pll) {
    const uint32_t mode = rd32(cc, pll + 0x00u);
    if ((rd32(cc, pll + 0x04u) & 1u) && (mode & 1u) && (mode & (1u << 31))) return true;
    wr32(cc, pll + 0x00u, mode | 4u); // RESET_N = 1
    wr32(cc, pll + 0x04u, 1u);        // RUN
    dsb();
    bool locked = false;
    for (unsigned i = 0; i < 2000u; ++i) {
        if (rd32(cc, pll + 0x00u) & (1u << 31)) { locked = true; break; }
        IODelay(2);
    }
    if (!locked) return false;
    wr32(cc, pll + 0x18u, rd32(cc, pll + 0x18u) | 1u); // PLL_OUT_MAIN
    wr32(cc, pll + 0x00u, rd32(cc, pll + 0x00u) | 1u); // OUTCTRL = 1
    dsb();
    return true;
}

static void pllDisable(volatile uint32_t *cc, uint32_t pll) {
    wr32(cc, pll + 0x00u, rd32(cc, pll + 0x00u) & ~1u); // OUTCTRL = 0
    dsb();
    IODelay(1);
    wr32(cc, pll + 0x18u, rd32(cc, pll + 0x18u) & ~7u); // outputs off
    wr32(cc, pll + 0x04u, 0u);                          // STANDBY
    dsb();
}

static bool rcgSet(volatile uint32_t *cc, uint32_t rcg, uint32_t cfg, bool clearMnd) {
    constexpr uint32_t kCfgMask = 0x1fu | (7u << 8) | (3u << 12);
    wr32(cc, rcg, rd32(cc, rcg) | 2u); // CMD_ROOT_EN
    dsb();
    bool ok = false;
    for (unsigned i = 0; i < 500u; ++i) {
        if (!(rd32(cc, rcg) & (1u << 31))) { ok = true; break; }
        IODelay(2);
    }
    if (ok) {
        if (clearMnd) {
            wr32(cc, rcg + 0x08u, 0u);
            wr32(cc, rcg + 0x0cu, 0u);
            wr32(cc, rcg + 0x10u, 0u);
        }
        wr32(cc, rcg + 0x04u, (rd32(cc, rcg + 0x04u) & ~kCfgMask) | (cfg & kCfgMask));
        wr32(cc, rcg, rd32(cc, rcg) | 1u); // CMD_UPDATE
        dsb();
        ok = false;
        for (unsigned i = 0; i < 500u; ++i) {
            if (!(rd32(cc, rcg) & 1u)) { ok = true; break; }
            IODelay(2);
        }
    }
    wr32(cc, rcg, rd32(cc, rcg) & ~2u);
    dsb();
    return ok;
}

static bool cbcrSet(volatile uint32_t *base, uint32_t reg, bool on, bool skipHalt = false) {
    const uint32_t cur = rd32(base, reg);
    if (cur == UINT32_MAX) return false;
    wr32(base, reg, on ? (cur | 1u) : (cur & ~1u));
    dsb();
    if (skipHalt || ((cur & 2u) && on)) return true;
    for (unsigned i = 0; i < 500u; ++i) {
        const bool off = (rd32(base, reg) & (1u << 31)) != 0u;
        if (off != on) return true;
        IODelay(2);
    }
    return false;
}

static int oppIndexForKhz(uint32_t khz) {
    for (unsigned i = 0; i < kOppCount; ++i) {
        if (khz <= kOpps[i].mdpKhz + 1000u) return static_cast<int>(i);
    }
    return static_cast<int>(kOppCount - 1u);
}

static void ensureRpmhLocked() {
    if (gRpmh.probed) return;
    gRpmh.probed = true;
    const bool okMm = opd2404_rpmh_lookup("mmcx.lvl", &gRpmh.mmcx) &&
                      opd2404_rpmh_lookup("mx.lvl", &gRpmh.mx) &&
                      opd2404_rpmh_lookup("MM0", &gRpmh.mm0) &&
                      opd2404_rpmh_lookup("MM1", &gRpmh.mm1);
    (void)opd2404_rpmh_lookup("SH0", &gRpmh.sh0);
    (void)opd2404_rpmh_lookup("MC0", &gRpmh.mc0);
    gRpmh.ready = okMm;
}

static bool voteRpmhLocked(int oppIdx) {
    ensureRpmhLocked();
    if (!gRpmh.ready) return false;
    uint32_t addrs[4] = {gRpmh.mmcx.address, gRpmh.mx.address, gRpmh.mm0.address, gRpmh.mm1.address};
    uint32_t vals[4] = {};
    if (oppIdx >= 0 && oppIdx < static_cast<int>(kOppCount)) {
        const MdpOpp &o = kOpps[oppIdx];
        vals[0] = opd2404_rpmh_arc_index(&gRpmh.mmcx, o.corner);
        vals[1] = opd2404_rpmh_arc_index(&gRpmh.mx, o.corner);
        // MM0 and MM1 share VCD 4; commit on MM1.
        vals[2] = opd2404_rpmh_encode_bcm(&gRpmh.mm0, o.mmKbps / 2u, o.mmKbps, 64u, false);
        vals[3] = opd2404_rpmh_encode_bcm(&gRpmh.mm1, o.mmKbps / 2u, o.mmKbps, 64u, true);
    } else {
        vals[0] = 0u;
        vals[1] = 0u;
        vals[2] = 0u;
        vals[3] = (1u << 30); // valid=0, commit=1
    }
    bool ok = opd2404_rpmh_send(OPD2404_RPMH_CLIENT_DPU, addrs, vals, 4u);
    if (ok && gRpmh.mc0.address && gRpmh.sh0.address) {
        uint32_t dAddrs[2] = {gRpmh.mc0.address, gRpmh.sh0.address};
        uint32_t dVals[2] = {1u << 30, 1u << 30};
        if (oppIdx >= 0 && oppIdx < static_cast<int>(kOppCount)) {
            const uint32_t ddr = kOpps[oppIdx].ddrKbps;
            dVals[0] = opd2404_rpmh_encode_bcm(&gRpmh.mc0, 0u, ddr, 4u, true);
            dVals[1] = opd2404_rpmh_encode_bcm(&gRpmh.sh0, 0u, ddr, 16u, true);
        }
        (void)opd2404_rpmh_send(OPD2404_RPMH_CLIENT_DPU, dAddrs, dVals, 2u);
    }
    if (ok) {
        __atomic_store_n(&gRpmhOpp, oppIdx, __ATOMIC_RELEASE);
        ++gDvfsStats[2];
    } else {
        ++gDvfsStats[3];
    }
    return ok;
}

static bool setMdpOppLocked(int targetIdx) {
    if (targetIdx < 0 || targetIdx >= static_cast<int>(kOppCount)) return false;
    if (!gGcc.va || !gDispCc.va || !gccDispAhbLive(gGcc.va)) return false;
    volatile uint32_t *cc = gDispCc.va;
    const uint32_t curKhz = readMdpKhzWithCc(gGcc.va, cc);
    const int curIdx = curKhz ? oppIndexForKhz(curKhz) : -1;
    const int peakIdx = (curIdx > targetIdx) ? curIdx : targetIdx;
    const uint32_t sel = (rd32(cc, kCcMdpRcg + 0x4u) >> 8) & 0x7u;

    if (curIdx == targetIdx && sel == 1u) {
        __atomic_store_n(&gCurOpp, targetIdx, __ATOMIC_RELEASE);
        gLastOppKhz = curKhz;
        if (gRpmhOpp != targetIdx) (void)voteRpmhLocked(targetIdx);
        return true;
    }

    // Raise voltage/bandwidth before changing clock (or seed vote on first switch).
    if (gRpmhOpp < peakIdx) {
        if (!voteRpmhLocked(peakIdx)) {
            ++gDvfsStats[1];
            return false;
        }
    }

    const uint32_t targetVco = kOpps[targetIdx].vcoKhz;
    bool ok = false;
    if (sel == 1u) {
        // Glitch-free PLL0 relock via PLL1 park (325 MHz when active, 200 MHz below).
        const int parkIdx = (peakIdx >= 2) ? 2 : 1;
        pllDisable(cc, kCcPll1);
        pllConfigure(cc, kCcPll1, kOpps[parkIdx].vcoKhz);
        if (!pllEnable(cc, kCcPll1)) {
            ++gDvfsStats[1];
            return false;
        }
        if (!rcgSet(cc, kCcMdpRcg, (4u << 8) | 5u, false)) {
            pllDisable(cc, kCcPll1);
            ++gDvfsStats[1];
            return false;
        }
        pllDisable(cc, kCcPll0);
        pllConfigure(cc, kCcPll0, targetVco);
        if (!pllEnable(cc, kCcPll0)) {
            // Stay safely clocked on PLL1 rather than stranding active scanout.
            __atomic_store_n(&gCurOpp, parkIdx, __ATOMIC_RELEASE);
            gLastOppKhz = readMdpKhzWithCc(gGcc.va, cc);
            ++gDvfsStats[1];
            return false;
        }
        ok = rcgSet(cc, kCcMdpRcg, (1u << 8) | 5u, false);
        if (ok) pllDisable(cc, kCcPll1);
    } else {
        // Currently on XO or previously parked on PLL1.
        pllDisable(cc, kCcPll0);
        pllConfigure(cc, kCcPll0, targetVco);
        if (pllEnable(cc, kCcPll0)) {
            ok = rcgSet(cc, kCcMdpRcg, (1u << 8) | 5u, false);
            if (ok && sel == 4u) pllDisable(cc, kCcPll1);
        }
    }

    if (!ok) {
        ++gDvfsStats[1];
        return false;
    }
    __atomic_store_n(&gCurOpp, targetIdx, __ATOMIC_RELEASE);
    gLastOppKhz = readMdpKhzWithCc(gGcc.va, cc);
    ++gDvfsStats[0];
    if (gRpmhOpp != targetIdx) (void)voteRpmhLocked(targetIdx);
    return true;
}

static void captureDsiBootLocked() {
    if (!gDsiSnapInited) {
        pad_dpu::dsi::initDefault(gDsiSnap);
        gDsiSnapInited = true;
    }
    if (!busLiveUnlocked() || !gDispCc.va) return;
    if (!ensureDsiMapsLocked()) return;
    auto rdDsi = [](unsigned i, uint32_t off) -> uint32_t { return rd32(gDsi[i].va, off); };
    auto rdPhy = [](unsigned i, uint32_t off) -> uint32_t { return rd32(gPhy[i].va, off); };
    pad_dpu::dsi::capture(gDsiSnap, rdDsi, rdPhy);
    if (gDsiSnap.captured) {
        volatile uint32_t *cc = gDispCc.va;
        gBootPclkCfg[0] = rd32(cc, kCcPclk0Rcg + 0x4u) & 0x371fu;
        gBootPclkCfg[1] = rd32(cc, kCcPclk1Rcg + 0x4u) & 0x371fu;
        gBootByteCfg[0] = rd32(cc, kCcByte0Rcg + 0x4u) & 0x371fu;
        gBootByteCfg[1] = rd32(cc, kCcByte1Rcg + 0x4u) & 0x371fu;
        gBootByteDiv[0] = rd32(cc, kCcByte0Div) & 0xfu;
        gBootByteDiv[1] = rd32(cc, kCcByte1Div) & 0xfu;
    }
}

static void gateDsiClocksLocked(volatile uint32_t *cc) {
    (void)cbcrSet(cc, kCcPclk0Cbcr, false);
    (void)cbcrSet(cc, kCcPclk1Cbcr, false);
    (void)cbcrSet(cc, kCcByte0IntfCbcr, false);
    (void)cbcrSet(cc, kCcByte0Cbcr, false);
    (void)cbcrSet(cc, kCcByte1IntfCbcr, false);
    (void)cbcrSet(cc, kCcByte1Cbcr, false);
    (void)rcgSet(cc, kCcPclk0Rcg, 0u, true);
    (void)rcgSet(cc, kCcPclk1Rcg, 0u, true);
    (void)rcgSet(cc, kCcByte0Rcg, 0u, false);
    (void)rcgSet(cc, kCcByte1Rcg, 0u, false);
}

static bool collapseMdssLocked() {
    if (gCollapsed || !gGcc.va || !gDispCc.va || !gccDispAhbLive(gGcc.va)) return true;
    __atomic_store_n(&gDsiLiveFast, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&gDpuBusLiveFast, 0u, __ATOMIC_RELEASE);
    volatile uint32_t *cc = gDispCc.va;
    gateDsiClocksLocked(cc);
    (void)cbcrSet(cc, kCcMdpCbcr, false);
    (void)cbcrSet(cc, kCcMdpLutCbcr, false, true);
    (void)cbcrSet(cc, kCcVsyncCbcr, false);
    (void)cbcrSet(cc, kCcEsc0Cbcr, false);
    (void)cbcrSet(cc, kCcEsc1Cbcr, false);
    (void)rcgSet(cc, kCcMdpRcg, 0u, false);
    (void)rcgSet(cc, kCcVsyncRcg, 1u, false);
    (void)rcgSet(cc, kCcEsc0Rcg, 0u, false);
    (void)rcgSet(cc, kCcEsc1Rcg, 0u, false);
    (void)rcgSet(cc, kCcAhbRcg, 1u, false);
    pllDisable(cc, kCcPll0);
    pllDisable(cc, kCcPll1);
    (void)cbcrSet(cc, kCcAhbCbcr, false);

    // Assert SW_COLLAPSE on MDSS_CORE_GDSC and wait for POWER_DOWN_COMPLETE (bit 15).
    wr32(cc, kCcGdsc, rd32(cc, kCcGdsc) | 1u);
    dsb();
    bool down = false;
    for (unsigned i = 0; i < 2000u; ++i) {
        if (rd32(cc, kCcGdsc + 0x4u) & (1u << 15)) { down = true; break; }
        IODelay(5);
    }
    if (!down) {
        ++gSleepStats[2];
        return false;
    }
    (void)cbcrSet(gGcc.va, kGccDispHfAxi, false, true);
    gCollapsed = true;
    __atomic_store_n(&gCurOpp, -1, __ATOMIC_RELEASE);
    gLastOppKhz = 0u;
    gDownSinceNs = 0u;
    (void)voteRpmhLocked(-1);
    ++gSleepStats[0];
    return true;
}

static bool liftMdssLocked() {
    if (!gGcc.va || !gDispCc.va) return false;
    // Raise MMCX/MX voltage & MNOC bandwidth to NOM before uncollapsing MDSS_CORE_GDSC
    // or locking PLL0 @ 1542 MHz. Uncollapsing MDSS with mmcx.lvl==0 faults the bus.
    bool rpmhOk = false;
    for (unsigned attempt = 0; attempt < 3u; ++attempt) {
        if (voteRpmhLocked(static_cast<int>(kOppCount - 1u))) {
            rpmhOk = true;
            break;
        }
        IOSleep(5);
    }
    if (!rpmhOk) {
        ++gSleepStats[3];
        return false;
    }
    IODelay(50);
    (void)cbcrSet(gGcc.va, kGccDispAhb, true, true);
    (void)cbcrSet(gGcc.va, kGccDispXo, true, true);
    (void)cbcrSet(gGcc.va, kGccDispHfAxi, true, true);
    IODelay(20);
    if (!gccDispAhbLive(gGcc.va)) {
        ++gSleepStats[3];
        return false;
    }

    volatile uint32_t *cc = gDispCc.va;
    (void)cbcrSet(cc, kCcXoCbcr, true, true);
    (void)cbcrSet(cc, kCcSleepCbcr, true, true);
    (void)cbcrSet(cc, kCcRsccVsync, true);
    (void)cbcrSet(cc, kCcRsccAhb, true);
    (void)cbcrSet(cc, kCcNonGdscAhb, true, true);
    (void)rcgSet(cc, kCcAhbRcg, 1u, false);

    if (!mdssGdscLive(cc)) {
        const uint32_t cur = rd32(cc, kCcGdsc);
        wr32(cc, kCcGdsc, (cur & ~3u) | (1u << 11)); // clear SW_COLLAPSE/HW_CTL, retain FF
        dsb();
        bool up = false;
        for (unsigned i = 0; i < 2000u; ++i) {
            if ((rd32(cc, kCcGdsc + 0x4u) & (3u << 15)) == (1u << 16)) { up = true; break; }
            IODelay(5);
        }
        if (!up) {
            ++gSleepStats[3];
            return false;
        }
        IODelay(20);
        wr32(cc, kCcGdsc, rd32(cc, kCcGdsc) | (1u << 11));
        dsb();
    }

    if (!cbcrSet(cc, kCcAhbCbcr, true)) {
        ++gSleepStats[3];
        return false;
    }
    const unsigned nom = kOppCount - 1u;
    pllDisable(cc, kCcPll0);
    pllConfigure(cc, kCcPll0, kOpps[nom].vcoKhz);
    if (!pllEnable(cc, kCcPll0)) {
        ++gSleepStats[3];
        return false;
    }
    if (!rcgSet(cc, kCcMdpRcg, (1u << 8) | 5u, false) ||
        !rcgSet(cc, kCcVsyncRcg, 1u, false) ||
        !rcgSet(cc, kCcEsc0Rcg, 0u, false) ||
        !rcgSet(cc, kCcEsc1Rcg, 0u, false) ||
        !cbcrSet(cc, kCcMdpCbcr, true) ||
        !cbcrSet(cc, kCcVsyncCbcr, true)) {
        ++gSleepStats[3];
        return false;
    }
    // Keep esc0/1 gated until opd2404_dpu_dsi_power_on (DSI_LINK_LP_CLK).

    gCollapsed = false;
    __atomic_store_n(&gCurOpp, static_cast<int>(nom), __ATOMIC_RELEASE);
    gLastOppKhz = readMdpKhzWithCc(gGcc.va, cc);
    gDownSinceNs = 0u;
    ++gSleepStats[1];
    __atomic_store_n(&gDpuBusLiveFast, 1u, __ATOMIC_RELEASE);
    return true;
}

static void vbifSetMemType(volatile uint32_t *v, uint32_t xin, uint32_t val) {
    if (xin >= 16u) return;
    const uint32_t reg = xin >= 8u ? kVbifMemtype1 : kVbifMemtype0;
    const uint32_t shift = (xin & 7u) * 4u;
    uint32_t cur = rd32(v, reg);
    cur = (cur & ~(0x7u << shift)) | ((val & 0x7u) << shift);
    wr32(v, reg, cur);
    wr32(v, kVbifAshared, 0u);
    wr32(v, kVbifAinnershared, 0u);
}

static void vbifSetOtLimit(volatile uint32_t *v, uint32_t xin, bool rd, uint32_t limit) {
    if (xin >= 16u) return;
    const uint32_t reg = (rd ? kVbifInRdLim0 : kVbifInWrLim0) + (xin / 4u) * 4u;
    const uint32_t shift = (xin % 4u) * 8u;
    uint32_t cur = rd32(v, reg);
    cur = (cur & ~(0xffu << shift)) | ((limit & 0xffu) << shift);
    wr32(v, reg, cur);
}

static void vbifSetQosTable(volatile uint32_t *v, uint32_t xin, const uint8_t tbl[16]) {
    if (xin >= 16u) return;
    const uint32_t shift = (xin & 7u) * 4u;
    const uint32_t mask = 0x7u << shift;
    const uint32_t hi = ((xin & 8u) >> 3) * 4u;
    for (uint32_t lvl = 0; lvl < 8u; ++lvl) {
        const uint32_t off = hi + lvl * 8u;
        uint32_t rp = rd32(v, kVbifQosRpRemap0 + off);
        uint32_t lv = rd32(v, kVbifQosLvlRemap0 + off);
        rp = (rp & ~mask) | ((uint32_t(tbl[lvl]) << shift) & mask);
        lv = (lv & ~mask) | ((uint32_t(tbl[lvl + 8u]) << shift) & mask);
        wr32(v, kVbifQosRpRemap0 + off, rp);
        wr32(v, kVbifQosLvlRemap0 + off, lv);
    }
}

static void snapBootVbif(volatile uint32_t *v) {
    if (gBootVbif.valid) return;
    gBootVbif.version = rd32(v, kVbifVersion);
    gBootVbif.clkon = rd32(v, kVbifClkon);
    gBootVbif.wrGather = rd32(v, kVbifWrGather);
    for (unsigned i = 0; i < 4u; ++i) {
        gBootVbif.rdLim[i] = rd32(v, kVbifInRdLim0 + i * 4u);
        gBootVbif.wrLim[i] = rd32(v, kVbifInWrLim0 + i * 4u);
    }
    gBootVbif.memtype[0] = rd32(v, kVbifMemtype0);
    gBootVbif.memtype[1] = rd32(v, kVbifMemtype1);
    gBootVbif.ashared = rd32(v, kVbifAshared);
    gBootVbif.ainnershared = rd32(v, kVbifAinnershared);
    gBootVbif.pndErr = rd32(v, kVbifXinPndErr);
    gBootVbif.srcErr = rd32(v, kVbifXinSrcErr);
    for (unsigned i = 0; i < 16u; ++i) {
        gBootVbif.rpRemap[i] = rd32(v, kVbifQosRpRemap0 + i * 4u);
        gBootVbif.lvlRemap[i] = rd32(v, kVbifQosLvlRemap0 + i * 4u);
    }
    gBootVbif.valid = true;
}

static void snapBootVig0(volatile uint32_t *dpu) {
    if (gBootVig0Qos.valid || !dpu) return;
    const uint32_t p = kPipeOff[0];
    gBootVig0Qos.fetchCfg = rd32(dpu, p + 0x48u);
    gBootVig0Qos.danger = rd32(dpu, p + 0x60u);
    gBootVig0Qos.safe = rd32(dpu, p + 0x64u);
    gBootVig0Qos.qosCtrl = rd32(dpu, p + 0x6cu);
    gBootVig0Qos.creq0 = rd32(dpu, p + 0x74u);
    gBootVig0Qos.creq1 = rd32(dpu, p + 0x78u);
    gBootVig0Qos.cdp = rd32(dpu, p + 0x134u);
    gBootVig0Qos.clkCtrl = rd32(dpu, p + 0x330u);
    gBootVig0Qos.valid = true;
}

struct FmtBuf {
    char *buf;
    size_t cap;
    size_t len;
    void add(const char *fmt, ...) __attribute__((format(printf, 2, 3))) {
        if (!buf || len + 1 >= cap) return;
        va_list ap;
        va_start(ap, fmt);
        int w = vsnprintf(buf + len, cap - len, fmt, ap);
        va_end(ap);
        if (w > 0) len += (size_t(w) < cap - len) ? size_t(w) : (cap - len - 1u);
    }
};

static uint16_t rdLe16(const uint8_t *p) { return uint16_t(p[0] | (uint16_t(p[1]) << 8)); }
static uint32_t rdLe32(const uint8_t *p) { return uint32_t(rdLe16(p)) | (uint32_t(rdLe16(p + 2)) << 16); }

static void dumpNonZeroRange(FmtBuf &f, const char *tag, volatile uint32_t *base,
                             uint32_t startOff, uint32_t endOff) {
    f.add("[%s %#x..%#x]", tag, startOff, endOff);
    unsigned col = 0;
    for (uint32_t off = startOff; off < endOff; off += 4u) {
        const uint32_t v = rd32(base, off);
        if (!v) continue;
        if ((col % 8u) == 0u) f.add("\n ");
        f.add(" %03x=%08x", off, v);
        ++col;
    }
    if (!col) f.add(" (all-zero)");
    f.add("\n");
}

static void dumpCmdDb(FmtBuf &f) {
    MmioWin w = mapWin(kCmdDbPhys, kCmdDbBytes);
    if (!w.va) { f.add("[CMD_DB] map failed\n"); return; }
    auto *copy = static_cast<uint8_t *>(IOMallocData(kCmdDbBytes));
    if (!copy) { unmapWin(w); f.add("[CMD_DB] alloc failed\n"); return; }
    auto *dst = reinterpret_cast<uint32_t *>(copy);
    for (size_t i = 0; i < kCmdDbBytes / 4u; ++i) dst[i] = w.va[i];
    unmapWin(w);
    const uint32_t ver = rdLe32(copy + 0u), magic = rdLe32(copy + 4u);
    f.add("[CMD_DB] ver=%#x magic=%#x\n", ver, magic);
    if (magic == QCOM_CMD_DB_MAGIC) {
        for (unsigned s = 0; s < 8u; ++s) {
            const uint8_t *sl = copy + 8u + 16u * s;
            const uint16_t id = rdLe16(sl + 0u);
            if (!id) break;
            const size_t heads = 144u + rdLe16(sl + 2u);
            const size_t data = 144u + rdLe16(sl + 4u);
            const size_t count = rdLe16(sl + 6u);
            const char *kind = id == 3u ? "ARC" : (id == 4u ? "VRM" : (id == 5u ? "BCM" : "OTH"));
            f.add(" SLAVE %s(%u) count=%zu:\n", kind, id, count);
            if (heads + count * 24u > kCmdDbBytes) continue;
            for (size_t e = 0; e < count; ++e) {
                const uint8_t *en = copy + heads + 24u * e;
                char name[9] = {};
                for (unsigned k = 0; k < 8u && en[k]; ++k)
                    name[k] = (en[k] >= 0x20 && en[k] < 0x7f) ? char(en[k]) : '?';
                const uint32_t addr = rdLe32(en + 16u);
                const size_t auxLen = rdLe16(en + 20u);
                const size_t auxAt = data + rdLe16(en + 22u);
                if (id == 3u && auxAt + auxLen <= kCmdDbBytes && auxLen >= 2u) {
                    f.add("  %-8s addr=%#x lvls=", name, addr);
                    for (size_t l = 0; l + 1u < auxLen && l < 32u; l += 2u) {
                        const uint16_t lv = rdLe16(copy + auxAt + l);
                        if (l && !lv) break;
                        f.add("%s%u", l ? "," : "", lv);
                    }
                    f.add("\n");
                } else if (id == 5u && auxAt + 4u <= kCmdDbBytes) {
                    const uint32_t aux0 = rdLe32(copy + auxAt);
                    const uint32_t aux1 = (auxLen >= 8u && auxAt + 8u <= kCmdDbBytes) ? rdLe32(copy + auxAt + 4u) : 0u;
                    f.add("  %-8s addr=%#x aux=%#x,%#x (len=%zu)\n", name, addr, aux0, aux1, auxLen);
                } else {
                    f.add("  %-8s addr=%#x len=%zu", name, addr, auxLen);
                    if (auxLen >= 4u && auxAt + 4u <= kCmdDbBytes)
                        f.add(" aux0=%#x", rdLe32(copy + auxAt));
                    f.add("\n");
                }
            }
        }
    }
    IOFreeData(copy, kCmdDbBytes);
}

} // namespace

extern "C" bool opd2404_dpu_power_init(void) {
    if (__atomic_load_n(&gInited, __ATOMIC_ACQUIRE)) return true;
    ensureLock();
    if (!gLock) return false;
    IOLockLock(gLock);
    if (!gInited) {
        if (!gDsiSnapInited) {
            pad_dpu::dsi::initDefault(gDsiSnap);
            gDsiSnapInited = true;
        }
        if (!gGcc.va) gGcc = mapWin(kGccDispPhys, 0x1000u);
        if (!gDispCc.va) gDispCc = mapWin(kDispCcPhys, 0x20000u);
        if (!gDpu.va) gDpu = mapWin(kDpuPhys, 0x84000u);
        if (!gVbif.va) gVbif = mapWin(kVbifPhys, 0x2000u);
        if (gGcc.va && gDispCc.va && gccDispAhbLive(gGcc.va)) {
            gBootMdpKhz = readMdpKhzWithCc(gGcc.va, gDispCc.va);
            if (gBootMdpKhz) {
                gLastOppKhz = gBootMdpKhz;
                __atomic_store_n(&gCurOpp, oppIndexForKhz(gBootMdpKhz), __ATOMIC_RELEASE);
            }
            if (mdssGdscLive(gDispCc.va) && mdssAhbLive(gDispCc.va)) {
                snapBootVig0(gDpu.va);
                if (gVbif.va) snapBootVbif(gVbif.va);
                captureDsiBootLocked();
                __atomic_store_n(&gDpuBusLiveFast, 1u, __ATOMIC_RELEASE);
            } else {
                gCollapsed = true;
                __atomic_store_n(&gDsiLiveFast, 0u, __ATOMIC_RELEASE);
                __atomic_store_n(&gDpuBusLiveFast, 0u, __ATOMIC_RELEASE);
            }
        }
        if (gGcc.va && gDispCc.va && gDpu.va && gVbif.va)
            __atomic_store_n(&gInited, true, __ATOMIC_RELEASE);
    }
    const bool ok = gInited;
    IOLockUnlock(gLock);
    return ok;
}

extern "C" bool opd2404_dpu_bus_live(void) {
    return busLiveUnlocked();
}

extern "C" bool opd2404_dpu_bus_live_fast(void) {
    return __atomic_load_n(&gDpuBusLiveFast, __ATOMIC_ACQUIRE) != 0u;
}

extern "C" bool opd2404_dpu_dsi_live_fast(void) {
    return __atomic_load_n(&gDpuBusLiveFast, __ATOMIC_ACQUIRE) != 0u &&
           __atomic_load_n(&gDsiLiveFast, __ATOMIC_ACQUIRE) != 0u;
}

extern "C" void opd2404_dpu_invalidate_qos_cache(void) {
    for (unsigned i = 0; i < 10u; ++i)
        __atomic_store_n(&gPipeQosKey[i], 0u, __ATOMIC_RELEASE);
}

extern "C" bool opd2404_dpu_vbif_init(void) {
    if (!opd2404_dpu_power_init() || !gLock) return false;
    IOLockLock(gLock);
    if (!busLiveUnlocked() || !gVbif.va) {
        IOLockUnlock(gLock);
        return false;
    }
    volatile uint32_t *v = gVbif.va;
    snapBootVbif(v);
    if (!__atomic_load_n(&opd2404_dpu_qos_enable, __ATOMIC_ACQUIRE)) {
        IOLockUnlock(gLock);
        return true;
    }
    const uint32_t oldClkon = rd32(v, kVbifClkon);
    wr32(v, kVbifClkon, oldClkon | 1u);
    dsb();
    for (uint32_t xin = 0; xin < 16u; ++xin)
        vbifSetMemType(v, xin, padVbifMemtype[xin]);
    for (unsigned i = 0; i < 10u; ++i) {
        const uint32_t xin = padSsppXinId[i];
        vbifSetOtLimit(v, xin, true, padVbifOtRd);
        vbifSetQosTable(v, xin, padVbifQosRt);
    }
    vbifSetOtLimit(v, 7u, true, padVbifOtRd);
    vbifSetQosTable(v, 7u, padVbifQosLut);
    uint32_t wg = rd32(v, kVbifWrGather);
    for (unsigned i = 0; i < 2u; ++i) {
        const uint32_t xin = padWbXinId[i];
        vbifSetOtLimit(v, xin, false, padVbifOtWr);
        vbifSetQosTable(v, xin, padVbifQosCwb);
        wg |= (1u << xin);
    }
    wr32(v, kVbifWrGather, wg);
    const uint32_t pnd = rd32(v, kVbifXinPndErr);
    const uint32_t src = rd32(v, kVbifXinSrcErr);
    if (pnd || src) {
        gVbifCleared[0] += (pnd != 0u);
        gVbifCleared[1] += (src != 0u);
        wr32(v, kVbifXinClrErr, pnd | src);
    }
    dsb();
    wr32(v, kVbifClkon, oldClkon);
    dsb();
    ++gVbifApplied;
    IOLockUnlock(gLock);
    return true;
}

extern "C" void opd2404_dpu_setup_pipe_qos(unsigned pipeIdx, bool isUbwc, bool isScaled,
                                           bool landscape, bool cdpEnable) {
    if (pipeIdx >= 10u) return;
    if (!__atomic_load_n(&opd2404_dpu_qos_enable, __ATOMIC_ACQUIRE)) return;
    volatile uint32_t *dpu = __atomic_load_n(&gDpu.va, __ATOMIC_ACQUIRE);
    if (!dpu || !opd2404_dpu_bus_live_fast() || !busLiveUnlocked()) return;
    const uint32_t key = 0x80000000u | (isUbwc ? 1u : 0u) | (isScaled ? 2u : 0u) |
                         (landscape ? 4u : 0u) | (cdpEnable ? 8u : 0u);
    if (__atomic_load_n(&gPipeQosKey[pipeIdx], __ATOMIC_RELAXED) == key) return;
    const unsigned usage = isUbwc ? 1u : 0u;
    const unsigned dsIdx = usage * 2u + (landscape ? 1u : 0u);
    const unsigned creqIdx = usage * 2u + (isScaled ? 1u : 0u);
    const uint32_t p = kPipeOff[pipeIdx];
    const uint64_t creq = padCreqLut[creqIdx];
    wr32(dpu, p + 0x60u, padDangerLut[dsIdx]);
    wr32(dpu, p + 0x64u, padSafeLut[dsIdx]);
    wr32(dpu, p + 0x74u, static_cast<uint32_t>(creq));
    wr32(dpu, p + 0x78u, static_cast<uint32_t>(creq >> 32));
    const uint32_t baseCtrl = gBootVig0Qos.valid ? gBootVig0Qos.qosCtrl : 0u;
    wr32(dpu, p + 0x6cu, baseCtrl | 1u);
    uint32_t cdp = 0u;
    if (cdpEnable && padCdpSetting[0]) {
        cdp |= 1u;
        if (isUbwc && padCdpSetting[1]) cdp |= (1u << 1);
        if (isUbwc) cdp |= (1u << 2);
        cdp |= (1u << 3);
    }
    wr32(dpu, p + 0x134u, cdp);
    __atomic_store_n(&gPipeQosKey[pipeIdx], key, __ATOMIC_RELAXED);
    __atomic_fetch_add(&gPipeQosWrites, 1u, __ATOMIC_RELAXED);
}

extern "C" void opd2404_dpu_setup_wb_qos(unsigned wbIdx, bool cdpEnable) {
    if (wbIdx >= 2u) return;
    if (!__atomic_load_n(&opd2404_dpu_qos_enable, __ATOMIC_ACQUIRE)) return;
    volatile uint32_t *dpu = __atomic_load_n(&gDpu.va, __ATOMIC_ACQUIRE);
    if (!dpu || !opd2404_dpu_bus_live_fast() || !busLiveUnlocked()) return;
    const uint32_t b = kWbOff[wbIdx];
    const uint64_t creq = padCreqLut[6u];
    wr32(dpu, b + 0x084u, padDangerLut[6u]);
    wr32(dpu, b + 0x088u, padSafeLut[6u]);
    wr32(dpu, b + 0x098u, static_cast<uint32_t>(creq));
    wr32(dpu, b + 0x09cu, static_cast<uint32_t>(creq >> 32));
    wr32(dpu, b + 0x090u, 1u);
    uint32_t cdp = 0u;
    if (cdpEnable && padCdpSetting[2]) cdp |= 1u | (1u << 3);
    wr32(dpu, b + 0x2b4u, cdp);
    __atomic_fetch_add(&gWbQosWrites, 1u, __ATOMIC_RELAXED);
}

extern "C" bool opd2404_dpu_power_ref(uint32_t clientMask, bool on) {
    if (!clientMask) return true;
    (void)opd2404_dpu_power_init();
    if (!gLock) return false;
    IOLockLock(gLock);
    const uint32_t prev = gRefMask;
    bool ok = true;
    if (on) {
        gRefMask |= clientMask;
        __atomic_store_n(&gRefMask, gRefMask, __ATOMIC_RELEASE);
        ++gRefEvents[0];
        if (gCollapsed || !busLiveUnlocked()) ok = liftMdssLocked();
    } else {
        gRefMask &= ~clientMask;
        __atomic_store_n(&gRefMask, gRefMask, __ATOMIC_RELEASE);
        ++gRefEvents[1];
        if (prev != 0u && gRefMask == 0u &&
            __atomic_load_n(&opd2404_dpu_deep_sleep_enable, __ATOMIC_ACQUIRE)) {
            ok = collapseMdssLocked();
        }
    }
    const bool live = busLiveUnlocked();
    IOLockUnlock(gLock);
    return on ? (ok && live) : ok;
}

extern "C" uint32_t opd2404_dpu_power_refmask(void) {
    return __atomic_load_n(&gRefMask, __ATOMIC_ACQUIRE);
}

extern "C" uint32_t opd2404_dpu_read_mdp_khz(void) {
    volatile uint32_t *gcc = __atomic_load_n(&gGcc.va, __ATOMIC_ACQUIRE);
    volatile uint32_t *cc = __atomic_load_n(&gDispCc.va, __ATOMIC_ACQUIRE);
    if (!gcc || !cc) return 0u;
    return readMdpKhzWithCc(gcc, cc);
}

extern "C" bool opd2404_dpu_set_mdp_khz(uint32_t targetKhz) {
    if (!targetKhz || !opd2404_dpu_power_init() || !gLock) return false;
    IOLockLock(gLock);
    const bool ok = busLiveUnlocked() && setMdpOppLocked(oppIndexForKhz(targetKhz));
    IOLockUnlock(gLock);
    return ok;
}

extern "C" void opd2404_dpu_update_perf(unsigned hz, unsigned layers, bool scaled,
                                        bool cwb, bool dpActive, bool anyUnderrun) {
    if (!__atomic_load_n(&gInited, __ATOMIC_ACQUIRE) || !gLock) return;
    if (!__atomic_load_n(&gRefMask, __ATOMIC_RELAXED)) return;
    const int ov = __atomic_load_n(&opd2404_dpu_mdp_override_khz, __ATOMIC_RELAXED);
    int wantIdx;
    if (ov > 0) {
        wantIdx = oppIndexForKhz(static_cast<uint32_t>(ov));
    } else if (!__atomic_load_n(&opd2404_dpu_dvfs_enable, __ATOMIC_RELAXED)) {
        wantIdx = static_cast<int>(kOppCount - 1u);
    } else if (dpActive || cwb || anyUnderrun) {
        wantIdx = static_cast<int>(kOppCount - 1u); // 514 MHz
    } else if (hz > 120u || scaled || layers >= 3u) {
        wantIdx = 3; // 402 MHz
    } else {
        wantIdx = 2; // 325 MHz (active floor)
    }
    const int curIdx = __atomic_load_n(&gCurOpp, __ATOMIC_RELAXED);
    const int rpmhIdx = __atomic_load_n(&gRpmhOpp, __ATOMIC_RELAXED);
    if (wantIdx == curIdx && rpmhIdx == curIdx) {
        if (gDownSinceNs) gDownSinceNs = 0u;
        return;
    }
    const bool lowering = (curIdx >= 0 && wantIdx < curIdx && ov <= 0 && !cwb);
    if (lowering) {
        const uint64_t t = nowNs();
        if (!gDownSinceNs) {
            gDownSinceNs = t;
            return;
        }
        if (t < gDownSinceNs + kDownHysteresisNs) return;
    } else {
        gDownSinceNs = 0u;
    }
    if (lowering) {
        if (!IOLockTryLock(gLock)) return;
    } else {
        IOLockLock(gLock);
    }
    if (!gCollapsed && gRefMask && busLiveUnlocked()) {
        (void)setMdpOppLocked(wantIdx);
        gDownSinceNs = 0u;
    }
    IOLockUnlock(gLock);
}

extern "C" void opd2404_dpu_dsi_capture_boot(void) {
    if (!opd2404_dpu_power_init() || !gLock) return;
    IOLockLock(gLock);
    captureDsiBootLocked();
    IOLockUnlock(gLock);
}

extern "C" bool opd2404_dpu_dsi_power_on(bool enableVideo) {
    if (!opd2404_dpu_power_init() || !gLock) return false;
    IOLockLock(gLock);
    if (!busLiveUnlocked() || !gDispCc.va || !ensureDsiMapsLocked()) {
        ++gDsiStats[2];
        IOLockUnlock(gLock);
        return false;
    }
    if (!gDsiSnapInited) {
        pad_dpu::dsi::initDefault(gDsiSnap);
        gDsiSnapInited = true;
    }
    volatile uint32_t *cc = gDispCc.va;
    auto rdDsi = [](unsigned i, uint32_t off) -> uint32_t { return rd32(gDsi[i].va, off); };
    auto wrDsi = [](unsigned i, uint32_t off, uint32_t v) { wr32(gDsi[i].va, off, v); dsb(); };
    auto rdPhy = [](unsigned i, uint32_t off) -> uint32_t { return rd32(gPhy[i].va, off); };
    auto wrPhy = [](unsigned i, uint32_t off, uint32_t v) { wr32(gPhy[i].va, off, v); dsb(); };
    auto delayUs = [](unsigned us) { IODelay(us); };

    // Exact stock dsi_display.c:9004-9054 + dsi_clk_manager.c:666-680 sequence:
    //   phy_sw_reset -> phy_enable -> ctrl_init + host_enable (DSI_EN only) ->
    //   DSI_LINK_LP_CLK (esc0/1) -> pll_enable -> DSI_LINK_HS_CLK (master then slave) ->
    //   PHY toggle_resync_fifo -> DSI_SOFT_RESET.
    pad_dpu::dsi::resetPhys(wrDsi, delayUs);
    bool ok = pad_dpu::dsi::enableOnePhy(gDsiSnap, 0u, rdPhy, wrPhy, delayUs) &&
              pad_dpu::dsi::enableOnePhy(gDsiSnap, 1u, rdPhy, wrPhy, delayUs);
    if (!ok) {
        ++gDsiStats[2];
        IOLockUnlock(gLock);
        return false;
    }

    pad_dpu::dsi::initAndEnableHosts(gDsiSnap, rdDsi, wrDsi, delayUs, enableVideo);

    if (!rcgSet(cc, kCcEsc0Rcg, 0u, false) ||
        !rcgSet(cc, kCcEsc1Rcg, 0u, false) ||
        !cbcrSet(cc, kCcEsc0Cbcr, true) ||
        !cbcrSet(cc, kCcEsc1Cbcr, true)) {
        ++gDsiStats[2];
        IOLockUnlock(gLock);
        return false;
    }

    uint32_t pllSt = 0u;
    ok = pad_dpu::dsi::enableSharedPll0(gDsiSnap, rdPhy, wrPhy, delayUs, &pllSt);
    if (!ok) {
        IODelay(500);
        ok = pad_dpu::dsi::enableSharedPll0(gDsiSnap, rdPhy, wrPhy, delayUs, &pllSt);
    }
    gDsiStats[3] = pllSt;
    if (!ok) {
        ++gDsiStats[2];
        IOLockUnlock(gLock);
        return false;
    }
    IODelay(20);

    // DSI_PLL0 is locked and CLK_CFG1 global clocks are enabled: switch DISPCC link RCGs.
    bool linkOk = rcgSet(cc, kCcPclk0Rcg, gBootPclkCfg[0], true) &&
                  rcgSet(cc, kCcPclk1Rcg, gBootPclkCfg[1], true) &&
                  rcgSet(cc, kCcByte0Rcg, gBootByteCfg[0], false) &&
                  rcgSet(cc, kCcByte1Rcg, gBootByteCfg[1], false);
    wr32(cc, kCcByte0Div, gBootByteDiv[0]);
    wr32(cc, kCcByte1Div, gBootByteDiv[1]);
    dsb();
    // Enable master (0) HS link clocks before slave (1).
    linkOk = linkOk &&
             cbcrSet(cc, kCcByte0Cbcr, true) &&
             cbcrSet(cc, kCcByte0IntfCbcr, true) &&
             cbcrSet(cc, kCcPclk0Cbcr, true) &&
             cbcrSet(cc, kCcByte1Cbcr, true) &&
             cbcrSet(cc, kCcByte1IntfCbcr, true) &&
             cbcrSet(cc, kCcPclk1Cbcr, true);
    if (!linkOk) {
        ++gDsiStats[2];
        IOLockUnlock(gLock);
        return false;
    }

    pad_dpu::dsi::toggleResyncFifo(wrPhy, delayUs);
    pad_dpu::dsi::softResetHosts(rdDsi, wrDsi, delayUs);
    gDsiStats[4] = rdDsi(0u, 0x008u);
    gDsiStats[5] = rdDsi(1u, 0x008u);
    gDsiStats[6] = rdDsi(0u, 0x00cu);
    gDsiStats[7] = rdDsi(1u, 0x00cu);
    gDsiPowered = true;
    __atomic_store_n(&gDsiLiveFast, 1u, __ATOMIC_RELEASE);
    ++gDsiStats[0];
    IOLockUnlock(gLock);
    return true;
}

extern "C" void opd2404_dpu_dsi_set_video(bool on) {
    if (!opd2404_dpu_power_init() || !gLock) return;
    IOLockLock(gLock);
    if (busLiveUnlocked() && ensureDsiMapsLocked()) {
        auto rdDsi = [](unsigned i, uint32_t off) -> uint32_t { return rd32(gDsi[i].va, off); };
        auto wrDsi = [](unsigned i, uint32_t off, uint32_t v) { wr32(gDsi[i].va, off, v); dsb(); };
        pad_dpu::dsi::setHostsVideo(gDsiSnap, rdDsi, wrDsi, on);
        if (!on) {
            // Wait for VIDEO_MODE_ENGINE_BUSY to clear (dsi_ctrl_hw_cmn_vid_engine_busy),
            // and soft-reset if either video or command engine remains stuck (dsi_ctrl.c:4146).
            bool stuck = false;
            for (unsigned i = 0; i < 2u; ++i) {
                bool vidBusy = true;
                for (unsigned t = 0; t < 50u; ++t) {
                    if (!(rdDsi(i, 0x008u) & (1u << 3))) { vidBusy = false; break; }
                    IOSleep(1);
                }
                if (vidBusy || (rdDsi(i, 0x008u) & 0x7u)) stuck = true;
            }
            if (stuck) pad_dpu::dsi::softResetHosts(rdDsi, wrDsi, [](unsigned us) { IODelay(us); });
        }
    }
    IOLockUnlock(gLock);
}

extern "C" void opd2404_dpu_dsi_power_off(void) {
    if (!opd2404_dpu_power_init() || !gLock) return;
    IOLockLock(gLock);
    __atomic_store_n(&gDsiLiveFast, 0u, __ATOMIC_RELEASE);
    if (busLiveUnlocked() && gDispCc.va && ensureDsiMapsLocked()) {
        // Capture live calibrated DSI/PHY state if not yet captured before turning off.
        if (!gDsiSnap.captured) captureDsiBootLocked();
        auto rdDsi = [](unsigned i, uint32_t off) -> uint32_t { return rd32(gDsi[i].va, off); };
        auto wrDsi = [](unsigned i, uint32_t off, uint32_t v) { wr32(gDsi[i].va, off, v); dsb(); };
        auto rdPhy = [](unsigned i, uint32_t off) -> uint32_t { return rd32(gPhy[i].va, off); };
        auto wrPhy = [](unsigned i, uint32_t off, uint32_t v) { wr32(gPhy[i].va, off, v); dsb(); };
        auto delayUs = [](unsigned us) { IODelay(us); };
        pad_dpu::dsi::disableHosts(rdDsi, wrDsi);
        gateDsiClocksLocked(gDispCc.va);
        (void)cbcrSet(gDispCc.va, kCcEsc0Cbcr, false);
        (void)cbcrSet(gDispCc.va, kCcEsc1Cbcr, false);
        pad_dpu::dsi::disablePhyAndPll(rdPhy, wrPhy, delayUs);
        gDsiPowered = false;
        ++gDsiStats[1];
    }
    IOLockUnlock(gLock);
}

extern "C" bool opd2404_dpu_lut_clk(bool enable) {
    if (!opd2404_dpu_power_init() || !gLock) return false;
    IOLockLock(gLock);
    bool ok = false;
    if (busLiveUnlocked() && gDispCc.va) {
        ok = cbcrSet(gDispCc.va, kCcMdpLutCbcr, enable, true);
        if (ok && enable) IODelay(2);
    }
    IOLockUnlock(gLock);
    return ok;
}

extern "C" void opd2404_dpu_rm_register_release(Opd2404DpuRmReleaseFn fn) {
    __atomic_store_n(&gRmReleaseFn, fn, __ATOMIC_RELEASE);
}

extern "C" bool opd2404_dpu_rm_acquire_dp(void) {
    __atomic_store_n(&gDpOwnsDma45, 1, __ATOMIC_RELEASE);
    Opd2404DpuRmReleaseFn fn = __atomic_load_n(&gRmReleaseFn, __ATOMIC_ACQUIRE);
    return fn ? fn() : true;
}

extern "C" void opd2404_dpu_rm_release_dp(void) {
    __atomic_store_n(&gDpOwnsDma45, 0, __ATOMIC_RELEASE);
}

extern "C" bool opd2404_dpu_rm_dp_active(void) {
    return __atomic_load_n(&gDpOwnsDma45, __ATOMIC_ACQUIRE) != 0;
}

extern "C" unsigned opd2404_dpu_power_report(char *buf, size_t size) {
    if (!buf || size < 32u) return 0u;
    FmtBuf f{buf, size, 0u};
    buf[0] = '\0';
    const bool ok = opd2404_dpu_power_init();
    const bool gLive = ok && gccDispAhbLive(gGcc.va);
    const bool gdsc = gLive && mdssGdscLive(gDispCc.va);
    const bool ahb = gLive && mdssAhbLive(gDispCc.va);
    const uint32_t mdpKhz = gLive ? readMdpKhzWithCc(gGcc.va, gDispCc.va) : 0u;
    const uint32_t ahbKhz = gLive ? readAhbKhzWithCc(gGcc.va, gDispCc.va) : 0u;
    const uint32_t pll0Khz = gLive ? readLucidOleKhz(gDispCc.va, kCcPll0) : 0u;
    const uint32_t pll1Khz = gLive ? readLucidOleKhz(gDispCc.va, kCcPll1) : 0u;
    f.add("DPU_POWER: init=%u gcc_ahb=%u gdsc=%u mdss_ahb=%u refs=%#x (on=%u off=%u) "
          "mdp_khz=%u boot_mdp_khz=%u ahb_khz=%u pll0_khz=%u pll1_khz=%u\n",
          ok, gLive, gdsc, ahb, __atomic_load_n(&gRefMask, __ATOMIC_RELAXED),
          gRefEvents[0], gRefEvents[1], mdpKhz, gBootMdpKhz, ahbKhz, pll0Khz, pll1Khz);
    f.add("DPU_DVFS: en=%d ov_khz=%d opp=%d rpmh_opp=%d last_khz=%u sw=%u fail=%u rpmh=%u/%u\n",
          __atomic_load_n(&opd2404_dpu_dvfs_enable, __ATOMIC_RELAXED),
          __atomic_load_n(&opd2404_dpu_mdp_override_khz, __ATOMIC_RELAXED),
          __atomic_load_n(&gCurOpp, __ATOMIC_RELAXED),
          __atomic_load_n(&gRpmhOpp, __ATOMIC_RELAXED),
          gLastOppKhz, gDvfsStats[0], gDvfsStats[1], gDvfsStats[2], gDvfsStats[3]);
    f.add("DPU_SLEEP: en=%d collapsed=%u down=%u up=%u to=%u/%u dsi=(on=%u cap=%u up=%u dn=%u fail=%u pll=%#x st=%#x/%#x fifo=%#x/%#x) dp_dma45=%d\n",
          __atomic_load_n(&opd2404_dpu_deep_sleep_enable, __ATOMIC_RELAXED),
          gCollapsed, gSleepStats[0], gSleepStats[1], gSleepStats[2], gSleepStats[3],
          gDsiPowered, gDsiSnap.captured, gDsiStats[0], gDsiStats[1], gDsiStats[2], gDsiStats[3],
          gDsiStats[4], gDsiStats[5], gDsiStats[6], gDsiStats[7],
          __atomic_load_n(&gDpOwnsDma45, __ATOMIC_RELAXED));
    f.add("DPU_QOS: en=%d vbif_init=%u vbif_clr=%u/%u pipe_wr=%u wb_wr=%u ot=%u/%u "
          "bw_min=%u bw_lo=%u bw_hi=%u\n",
          __atomic_load_n(&opd2404_dpu_qos_enable, __ATOMIC_RELAXED),
          gVbifApplied, gVbifCleared[0], gVbifCleared[1],
          __atomic_load_n(&gPipeQosWrites, __ATOMIC_RELAXED),
          __atomic_load_n(&gWbQosWrites, __ATOMIC_RELAXED),
          padVbifOtRd, padVbifOtWr, padMinCoreIbKbps, padMaxBwLowKbps, padMaxBwHighKbps);
    if (f.len + 64u < f.cap) f.len += opd2404_rpmh_report(f.buf + f.len, f.cap - f.len);
    if (gBootVig0Qos.valid) {
        f.add("BOOT_VIG0_QOS: fetch=%#x danger=%#x safe=%#x ctrl=%#x creq=%#x:%#x cdp=%#x clk=%#x\n",
              gBootVig0Qos.fetchCfg, gBootVig0Qos.danger, gBootVig0Qos.safe, gBootVig0Qos.qosCtrl,
              gBootVig0Qos.creq1, gBootVig0Qos.creq0, gBootVig0Qos.cdp, gBootVig0Qos.clkCtrl);
    }
    if (gBootVbif.valid) {
        f.add("BOOT_VBIF: ver=%#x clkon=%#x wg=%#x mem=%#x/%#x sh=%#x/%#x err=%#x/%#x "
              "rd=%#x,%#x,%#x,%#x wr=%#x,%#x,%#x,%#x\n",
              gBootVbif.version, gBootVbif.clkon, gBootVbif.wrGather,
              gBootVbif.memtype[0], gBootVbif.memtype[1], gBootVbif.ashared, gBootVbif.ainnershared,
              gBootVbif.pndErr, gBootVbif.srcErr,
              gBootVbif.rdLim[0], gBootVbif.rdLim[1], gBootVbif.rdLim[2], gBootVbif.rdLim[3],
              gBootVbif.wrLim[0], gBootVbif.wrLim[1], gBootVbif.wrLim[2], gBootVbif.wrLim[3]);
    }
    return static_cast<unsigned>(f.len);
}

extern "C" unsigned opd2404_dpu_dump_report(char *buf, size_t size) {
    if (!buf || size < 64u) return 0u;
    FmtBuf f{buf, size, 0u};
    buf[0] = '\0';
    if (!opd2404_dpu_power_init()) {
        f.add("dpu_dump: init failed\n");
        return static_cast<unsigned>(f.len);
    }
    f.len += opd2404_dpu_power_report(buf + f.len, size - f.len);

    // 1. GCC_DISP (0x00127000)
    f.add("[GCC_DISP]");
    for (uint32_t off = 0x0u; off <= 0x3cu; off += 4u)
        f.add(" %02x=%08x", off, rd32(gGcc.va, off));
    f.add("\n");
    if (!gccDispAhbLive(gGcc.va)) {
        f.add("[DISPCC] gated (GCC_DISP_AHB off)\n");
        dumpCmdDb(f);
        return static_cast<unsigned>(f.len);
    }

    // 2. DISPCC (0x0af00000)
    volatile uint32_t *cc = gDispCc.va;
    auto dumpPll = [&](const char *name, uint32_t base) {
        f.add("[%s @%#x]", name, base);
        for (uint32_t off = 0u; off <= 0x40u; off += 4u)
            f.add(" %02x=%08x", off, rd32(cc, base + off));
        f.add("\n");
    };
    dumpPll("DISPCC_PLL0", kCcPll0);
    dumpPll("DISPCC_PLL1", kCcPll1);
    f.add("[DISPCC_GDSC] %04x=%08x %04x=%08x %04x=%08x %04x=%08x misc=%08x xo=%08x sleep=%08x\n",
          0x9000u, rd32(cc, 0x9000u), 0x9004u, rd32(cc, 0x9004u),
          0x9008u, rd32(cc, 0x9008u), 0x900cu, rd32(cc, 0x900cu),
          rd32(cc, kCcMiscCmd), rd32(cc, kCcXoCbcr), rd32(cc, kCcSleepCbcr));
    static constexpr uint32_t kCcRcgs[] = {
        kCcPclk0Rcg, kCcPclk1Rcg, kCcMdpRcg, kCcVsyncRcg, kCcByte0Rcg,
        kCcByte1Rcg, kCcEsc0Rcg, kCcEsc1Rcg, kCcAhbRcg,
    };
    f.add("[DISPCC_RCG]\n");
    for (uint32_t r : kCcRcgs) {
        f.add(" %04x: cmd=%08x cfg=%08x m=%08x n=%08x d=%08x\n",
              r, rd32(cc, r), rd32(cc, r + 4u), rd32(cc, r + 8u), rd32(cc, r + 0xcu), rd32(cc, r + 0x10u));
    }
    f.add(" byte0_div(8120)=%08x byte1_div(813c)=%08x\n", rd32(cc, kCcByte0Div), rd32(cc, kCcByte1Div));
    static constexpr uint32_t kCcCbcrs[] = {
        kCcPclk0Cbcr, kCcPclk1Cbcr, kCcMdpCbcr, 0x8010u, kCcMdpLutCbcr, kCcVsyncCbcr,
        kCcByte0Cbcr, kCcByte0IntfCbcr, kCcByte1Cbcr, kCcByte1IntfCbcr,
        kCcEsc0Cbcr, kCcEsc1Cbcr, kCcAhbCbcr, kCcNonGdscAhb, kCcRsccVsync, kCcRsccAhb,
    };
    f.add("[DISPCC_CBCR]");
    for (uint32_t r : kCcCbcrs) f.add(" %04x=%08x", r, rd32(cc, r));
    f.add("\n");

    const bool gdsc = mdssGdscLive(cc), ahb = mdssAhbLive(cc);
    if (!gdsc || !ahb) {
        f.add("[MDSS] gated (gdsc=%u ahb=%u)\n", gdsc, ahb);
    } else {
        volatile uint32_t *d = gDpu.va;
        f.add("[DPU_TOP] hw=%08x intr=%08x mdp_ver=%08x intr_en=%08x intr_st=%08x "
              "ubwc=(%08x,%08x,%08x) dec=%08x uidle_en=%08x\n",
              rd32(d, 0x0u), rd32(d, 0x10u), rd32(d, 0x1000u),
              rd32(d, 0x1010u), rd32(d, 0x1014u),
              rd32(d, 0x144u), rd32(d, 0x150u), rd32(d, 0x154u),
              rd32(d, 0x58u), rd32(d, 0x80000u));
        f.add("[DPU_CTL0]");
        static constexpr uint32_t kCtlOffs[] = {
            0x00,0x04,0x08,0x0c,0x14,0x18,0x1c,0x30,0x40,0x44,0x48,0x4c,
            0x64,0x70,0x74,0x78,0x7c,0xa0,0xa4,0xa8,0xac,0xb8,0xbc,0xc0,0xc4,0xd0,
            0xe0,0xe4,0xe8,0xec,0xf0,0xf4,0xf8,0xfc,0x108,0x10c,0x134,0x138,
        };
        for (uint32_t o : kCtlOffs) f.add(" %03x=%08x", o, rd32(d, 0x16000u + o));
        f.add("\n");
        for (unsigned i = 0; i < 4u; ++i) {
            const uint32_t lm = 0x45000u + i * 0x1000u;
            const uint32_t pp = 0x6a000u + i * 0x1000u;
            f.add("[LM%u] op=%08x sz=%08x b0=%08x/%08x bc=%08x/%08x",
                  i, rd32(d, lm), rd32(d, lm + 4u), rd32(d, lm + 8u), rd32(d, lm + 0x10u),
                  rd32(d, lm + 0x18u), rd32(d, lm + 0x1cu));
            for (unsigned st = 0; st < 8u; ++st)
                f.add(" s%u=%08x/%08x", st, rd32(d, lm + 0x20u + st * 0x18u), rd32(d, lm + 0x24u + st * 0x18u));
            f.add("\n");
            f.add("[PP%u] te=%08x dsc=%08x mux=%08x dither=%08x\n",
                  i, rd32(d, pp), rd32(d, pp + 0xcu), rd32(d, pp + 0xd0u), rd32(d, pp + 0xe0u));
        }
        f.add("[MERGE_3D] 0=(%08x,%08x) 1=(%08x,%08x) 2=(%08x,%08x)\n",
              rd32(d, 0x4f000u), rd32(d, 0x4f004u),
              rd32(d, 0x50000u), rd32(d, 0x50004u),
              rd32(d, 0x51000u), rd32(d, 0x51004u));
        f.add("[DSC_CMN] 0=%08x 1=%08x 2=%08x\n",
              rd32(d, 0x81000u), rd32(d, 0x82000u), rd32(d, 0x83000u));
        for (unsigned i = 0; i < 4u; ++i) {
            const uint32_t wrp = 0x81f00u + (i / 2u) * 0x1000u + (i % 2u) * 0x80u;
            const uint32_t enc = 0x81100u + (i / 2u) * 0x1000u + (i % 2u) * 0x100u;
            f.add("[DSC%u_WRP] enc0=%08x mux=%08x cfg=%08x swap=%08x mrg=%08x aln=%08x\n",
                  i, rd32(d, enc), rd32(d, wrp), rd32(d, wrp + 4u),
                  rd32(d, wrp + 8u), rd32(d, wrp + 0x10u), rd32(d, wrp + 0x14u));
        }
        for (unsigned i = 0; i < 2u; ++i) {
            const uint32_t itf = 0x36000u + i * 0x1000u;
            f.add("[INTF%u]", i + 1u);
            for (uint32_t o = 0x00u; o <= 0x90u; o += 4u) f.add(" %02x=%08x", o, rd32(d, itf + o));
            f.add(" ac=%08x b0=%08x 170=%08x 25c=%08x 268=%08x 294=%08x\n",
                  rd32(d, itf + 0xacu), rd32(d, itf + 0xb0u), rd32(d, itf + 0x170u),
                  rd32(d, itf + 0x25cu), rd32(d, itf + 0x268u), rd32(d, itf + 0x294u));
        }
        f.add("[DSPP0] op=%08x hsic=%08x dither=%08x gamut=%08x igc=%08x pcc=%08x gc=%08x\n",
              rd32(d, 0x55000u), rd32(d, 0x55800u), rd32(d, 0x5582cu),
              rd32(d, 0x56000u), rd32(d, 0x56260u), rd32(d, 0x56700u), rd32(d, 0x567c0u));
        static constexpr unsigned kQosPipes[3] = {0u, 4u, 8u};
        for (unsigned idx : kQosPipes) {
            const uint32_t p = kPipeOff[idx];
            f.add("[PIPE%u_QOS] fetch=%08x dng=%08x safe=%08x ctrl=%08x creq=%08x:%08x cdp=%08x clk=%08x\n",
                  idx, rd32(d, p + 0x48u), rd32(d, p + 0x60u), rd32(d, p + 0x64u),
                  rd32(d, p + 0x6cu), rd32(d, p + 0x78u), rd32(d, p + 0x74u),
                  rd32(d, p + 0x134u), rd32(d, p + 0x330u));
        }
        volatile uint32_t *v = gVbif.va;
        f.add("[VBIF_LIVE] ver=%08x clkon=%08x wg=%08x mem=%08x/%08x sh=%08x/%08x err=%08x/%08x\n",
              rd32(v, kVbifVersion), rd32(v, kVbifClkon), rd32(v, kVbifWrGather),
              rd32(v, kVbifMemtype0), rd32(v, kVbifMemtype1),
              rd32(v, kVbifAshared), rd32(v, kVbifAinnershared),
              rd32(v, kVbifXinPndErr), rd32(v, kVbifXinSrcErr));
        f.add(" rd_lim=");
        for (unsigned i = 0; i < 4u; ++i) f.add("%08x ", rd32(v, kVbifInRdLim0 + i * 4u));
        f.add("wr_lim=");
        for (unsigned i = 0; i < 4u; ++i) f.add("%08x ", rd32(v, kVbifInWrLim0 + i * 4u));
        f.add("\n");
        if (gBootVbif.valid) {
            f.add(" boot_rp0..7=");
            for (unsigned i = 0; i < 8u; ++i) f.add("%08x ", gBootVbif.rpRemap[i]);
            f.add("\n boot_lv0..7=");
            for (unsigned i = 0; i < 8u; ++i) f.add("%08x ", gBootVbif.lvlRemap[i]);
            f.add("\n");
        }
        f.add(" live_rp0..15=");
        for (unsigned i = 0; i < 16u; ++i) f.add("%08x ", rd32(v, kVbifQosRpRemap0 + i * 4u));
        f.add("\n live_lv0..15=");
        for (unsigned i = 0; i < 16u; ++i) f.add("%08x ", rd32(v, kVbifQosLvlRemap0 + i * 4u));
        f.add("\n");
        auto dumpList = [&](const char *tag, uint32_t base, const uint32_t *offs, size_t n) {
            f.add("[%s]", tag);
            for (size_t i = 0; i < n; ++i) f.add(" %03x=%08x", offs[i], rd32(d, base + offs[i]));
            f.add("\n");
        };
        static constexpr uint32_t kTopOffs[] = { 0x028, 0x2f4, 0x2f8, 0x360, 0x364, 0x3f0 };
        static constexpr uint32_t kSsppOffs[] = {
            0x00,0x08,0x0c,0x10,0x14,0x24,0x28,0x30,0x34,0x38,0x3c,0x40,0x44,0x48,
            0x60,0x64,0x6c,0x74,0x78,0xb4,0x100,0x104,0x108,0x12c,0x134,0x138,0x170,0x1f0,0x1f8,0x330,0x334
        };
        static constexpr uint32_t kWbOffs[] = {
            0x00,0x04,0x08,0x0c,0x1c,0x20,0x48,0x74,0x78,0x84,0x88,0x90,0x94,0x98,0x9c,
            0x144,0x150,0x154,0x158,0x178,0x17c,0x184,0x2b0,0x2b4,0x2bc,0x2c0,0x2c4
        };
        static constexpr uint32_t kDcwbOffs[] = { 0x0e0, 0x200, 0x204, 0x4e0, 0x600, 0x604, 0x700, 0x704 };
        static constexpr uint32_t kUidleOffs[] = { 0x00, 0x04, 0x08, 0x0c };
        dumpList("MDP_STAT", 0x1000u, kTopOffs, sizeof(kTopOffs) / 4u);
        dumpList("VIG0", 0x5000u, kSsppOffs, sizeof(kSsppOffs) / 4u);
        dumpList("DMA0", 0x25000u, kSsppOffs, sizeof(kSsppOffs) / 4u);
        dumpList("WB0", 0x65000u, kWbOffs, sizeof(kWbOffs) / 4u);
        dumpList("WB1", 0x66000u, kWbOffs, sizeof(kWbOffs) / 4u);
        dumpList("DCWB0", 0x67000u, kDcwbOffs, sizeof(kDcwbOffs) / 4u);
        dumpList("DCWB1", 0x7f000u, kDcwbOffs, sizeof(kDcwbOffs) / 4u);
        dumpList("UIDLE", 0x80000u, kUidleOffs, sizeof(kUidleOffs) / 4u);
        MmioWin dsi0 = mapWin(kDsi0Phys, 0x400u);
        MmioWin dsi1 = mapWin(kDsi1Phys, 0x400u);
        MmioWin phy0 = mapWin(kDsiPhy0Phys, 0x1000u);
        MmioWin phy1 = mapWin(kDsiPhy1Phys, 0x1000u);
        if (dsi0.va) dumpNonZeroRange(f, "DSI0", dsi0.va, 0x0u, 0x380u);
        if (dsi1.va) dumpNonZeroRange(f, "DSI1", dsi1.va, 0x0u, 0x380u);
        if (phy0.va) {
            dumpNonZeroRange(f, "DSI_PHY0_CMN", phy0.va, 0x0u, 0x200u);
            dumpNonZeroRange(f, "DSI_PHY0_LANE", phy0.va, 0x200u, 0x480u);
            dumpNonZeroRange(f, "DSI_PLL0", phy0.va, 0x500u, 0x780u);
        }
        if (phy1.va) {
            dumpNonZeroRange(f, "DSI_PHY1_CMN", phy1.va, 0x0u, 0x200u);
            dumpNonZeroRange(f, "DSI_PHY1_LANE", phy1.va, 0x200u, 0x480u);
            dumpNonZeroRange(f, "DSI_PLL1", phy1.va, 0x500u, 0x780u);
        }
        unmapWin(dsi0); unmapWin(dsi1); unmapWin(phy0); unmapWin(phy1);
    }

    if (rsccAhbLive(cc)) {
        MmioWin rsc = mapWin(kDispRscPhys, 0x4000u);
        if (rsc.va) {
            f.add("[DISP_RSCC] id=%08x drv0_id=%08x drv0_cfg=%08x tcs_irq=%08x\n",
                  rd32(rsc.va, 0x0u), rd32(rsc.va, 0x1c00u), rd32(rsc.va, 0x1c04u),
                  rd32(rsc.va, 0x1c08u));
            unmapWin(rsc);
        }
    } else {
        f.add("[DISP_RSCC] gated (rscc_ahb=%08x)\n", rd32(cc, kCcRsccAhb));
    }

    dumpCmdDb(f);
    return static_cast<unsigned>(f.len);
}
