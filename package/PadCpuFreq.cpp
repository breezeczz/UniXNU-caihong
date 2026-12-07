// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2404 / SM8650 4-domain CPU EPSS + L3 DVFS driver.
// Hardware domains from bound OPD2404 stock FDT (qcom,cpufreq-epss):
//   domain 0 (0x17d91000): cpu 0, 1       (2x Cortex-A520, E cluster)
//   domain 1 (0x17d92000): cpu 5, 6       (2x Cortex-A720-low, P cluster)
//   domain 2 (0x17d93000): cpu 7          (1x Cortex-X4, Prime cluster)
//   domain 3 (0x17d94000): cpu 2, 3, 4    (3x Cortex-A720-high, P cluster)
//   L3 EPSS  (0x17d90000): shared-offset vote 0x90, LUT 0x100
// Boot arg `opd2404-cpufreq=<mode>` (default 4):
//   0  disabled
//   1  read-only: map windows, parse LUTs, report live state
//   3  static max non-turbo level on all 4 domains + L3
//   4  16 ms dynamic governor with GPU frame floor + L3 scaling
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <pexpert/pexpert.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <string.h>
#include "PadPlatformLock.h"
#include "QcomRpmh.h"

extern "C" {
extern uint64_t opd2404_cpu_idle_mach(int cpu) __attribute__((weak_import));
extern volatile uint32_t native_adreno_method_stats[22][4] __attribute__((weak_import));
extern volatile int32_t opd2404_thermal_now[8] __attribute__((weak_import));
extern void opd2404_thermal_sample(void) __attribute__((weak_import));
extern unsigned armcpu_pad_sgi_probe(char *out, unsigned size) __attribute__((weak_import));
}

namespace {
constexpr unsigned kDomains = 4;
constexpr unsigned kCpus = 8;
constexpr uint64_t kDomainBase[kDomains] = {0x17d91000, 0x17d92000, 0x17d93000, 0x17d94000};
constexpr unsigned kDomainCpus[kDomains] = {2, 2, 1, 3};
constexpr unsigned kCpuDomain[kCpus] = {0, 0, 3, 3, 3, 1, 1, 2};
constexpr uint64_t kL3Base = 0x17d90000;
constexpr uint64_t kWindowSize = 0x1000;
constexpr uint32_t kRegEnable = 0x0;
constexpr uint32_t kRegDomainState = 0x20;
constexpr uint32_t kRegL3Vote = 0x90;
constexpr uint32_t kRegDcvsCtrl = 0xb0;
constexpr uint32_t kRegFreqLut = 0x100;
constexpr uint32_t kRegPerfState = 0x320;
constexpr unsigned kLutEntries = 40;
constexpr uint32_t kXoKHz = 19200;
constexpr uint32_t kGpllHalfKHz = 300000;

// SM8650 RPMh BCM voting for CPU-side LLCC (SH0) + LPDDR5X (MC0) + ACV perfmode.
// Addresses/aux come directly from the board's AOP cmd-db (0x81c60000); votes go
// through APSS RSC DRV2 (0x17a20000, TCS 2) serialized by PadPlatformResource::Rpmh.
constexpr uint64_t kRscBase = 0x17a20000ULL;
constexpr uint64_t kRscSize = 0x10000ULL;
constexpr uint32_t kRscTcs = 0xd00u;
constexpr unsigned kOwnedTcs = 2u;
constexpr uint64_t kCmdDbBase = 0x81c60000ULL;
constexpr uint32_t kCmdDbSize = 0x20000u;
constexpr unsigned kDdrLevels = 10u;
constexpr uint32_t kCpuDdrKbps[kDdrLevels] = {
    0u, 2136718u, 3000000u, 6074218u, 6671875u,
    8171875u, 10687500u, 12449218u, 14398437u, 16500000u
};

struct BcmInfo {
    uint32_t addr;
    uint32_t unit;
    uint16_t width;
    uint8_t vcd;
    bool valid;
};

struct CpuDdrVoter {
    IOMemoryMap *rscMap;
    uintptr_t rscVa;
    BcmInfo sh0;
    BcmInfo mc0;
    BcmInfo acv;
    uint32_t addrs[3];
    uint32_t words[kDdrLevels][3];
    unsigned count;
    bool ready;
    unsigned curLevel;
    uint32_t votesOk;
    uint32_t votesFail;
};

CpuDdrVoter gDdr = {};
unsigned gDdrEnable = 1;

struct Window {
    IOMemoryMap *map;
    uintptr_t va;
    int voted;
    uint32_t votedKHz;
    uint32_t preKHz;
    uint32_t minKHz;
    uint32_t maxKHz;
    unsigned rawRows;
    unsigned usableRows;
    uint32_t dcvsCtrl;
};

struct Levels {
    unsigned count;
    uint8_t index[kLutEntries];
    uint32_t khz[kLutEntries];
};

Window gDomain[kDomains], gL3;
Levels gLevels[kDomains], gL3Levels;
unsigned gMode = 4;
uint32_t gCapKHz = 0;
uint32_t gFloorKHz = 0;
unsigned gFrameMs = 300;
unsigned gFramePct = 60;
IOLock *gLock = nullptr;
unsigned gStarted = 0;
volatile uint32_t gStage = 0;
volatile uint32_t gGovChanges[kDomains];
volatile uint32_t gGovMeanMHz[kDomains];
volatile uint32_t gGovMeanBusy[kDomains];
volatile uint32_t gThrottleBusy[kDomains];
volatile uint32_t gThrottleHits[kDomains];
volatile uint32_t gThrottleMinMHz[kDomains];
volatile uint32_t gFrameWindows = 0;
volatile uint32_t gCurBusyPm[kDomains];

inline uint32_t rd32(uintptr_t base, uint32_t reg) {
    return *reinterpret_cast<volatile uint32_t *>(base + reg);
}

inline void wr32(uintptr_t base, uint32_t reg, uint32_t value) {
    *reinterpret_cast<volatile uint32_t *>(base + reg) = value;
    __asm__ volatile("dsb sy" ::: "memory");
}

inline uint32_t lutKHz(uint32_t row) {
    const uint32_t src = row >> 30;
    const uint32_t lval = row & 0xff;
    return src ? kXoKHz * lval : kGpllHalfKHz;
}

inline uint16_t le16p(const uint8_t *p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

inline uint32_t le32p(const uint8_t *p) {
    return static_cast<uint32_t>(le16p(p)) | (static_cast<uint32_t>(le16p(p + 2)) << 16);
}

bool parseCmdDbBcm(const uint8_t *db, size_t bytes, const char *name, bool needUnitWidth, BcmInfo &out) {
    out = {};
    if (!db || bytes < 144u || le32p(db + 4) != QCOM_CMD_DB_MAGIC) return false;
    uint8_t id[8] = {};
    for (unsigned i = 0; i < 8u && name[i]; ++i) id[i] = static_cast<uint8_t>(name[i]);
    for (unsigned s = 0; s < 8u; ++s) {
        const uint8_t *slv = db + 8u + 16u * s;
        const uint16_t slvId = le16p(slv);
        if (!slvId) break;
        if (slvId != 5u) continue;  // BCM slave
        const size_t heads = 144u + le16p(slv + 2);
        const size_t data = 144u + le16p(slv + 4);
        const size_t cnt = le16p(slv + 6);
        if (heads > bytes || cnt * 24u > bytes - heads) return false;
        for (size_t e = 0; e < cnt; ++e) {
            const uint8_t *ent = db + heads + 24u * e;
            bool match = true;
            for (unsigned i = 0; i < 8u; ++i) {
                if (ent[i] != id[i]) { match = false; break; }
            }
            if (!match) continue;
            const uint32_t addr = le32p(ent + 16);
            const size_t auxLen = le16p(ent + 20);
            const size_t auxOff = data + le16p(ent + 22);
            if (!addr || (addr & 3u) || auxLen != 8u || auxOff > bytes || auxLen > bytes - auxOff) return false;
            const uint8_t *aux = db + auxOff;
            const uint32_t unit = le32p(aux);
            const uint16_t width = le16p(aux + 4);
            const uint8_t vcd = aux[6];
            if (needUnitWidth && (!unit || !width)) return false;
            out.addr = addr;
            out.unit = unit;
            out.width = width;
            out.vcd = vcd;
            out.valid = true;
            return true;
        }
    }
    return false;
}

bool initCpuDdrVoter() {
    if (gDdr.ready) return true;
    IODeviceMemory *dbMem = IODeviceMemory::withRange(kCmdDbBase, kCmdDbSize);
    IOMemoryMap *dbMap = dbMem ? dbMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (dbMem) dbMem->release();
    uint8_t *copy = dbMap ? static_cast<uint8_t *>(IOMallocData(kCmdDbSize)) : nullptr;
    bool ok = false;
    if (dbMap && copy) {
        const uintptr_t dbVa = static_cast<uintptr_t>(dbMap->getVirtualAddress());
        for (uint32_t off = 0; off < kCmdDbSize; off += 4u) {
            const uint32_t w = rd32(dbVa, off);
            memcpy(copy + off, &w, 4u);
        }
        const bool haveSh0 = parseCmdDbBcm(copy, kCmdDbSize, "SH0", true, gDdr.sh0);
        const bool haveMc0 = parseCmdDbBcm(copy, kCmdDbSize, "MC0", true, gDdr.mc0);
        const bool haveAcv = parseCmdDbBcm(copy, kCmdDbSize, "ACV", false, gDdr.acv);
        if (haveSh0 && haveMc0) {
            BcmInfo list[3] = {gDdr.sh0, gDdr.mc0, gDdr.acv};
            const unsigned busw[3] = {16u, 4u, 0u};
            const bool fixed[3] = {false, false, true};
            gDdr.count = haveAcv ? 3u : 2u;
            for (unsigned j = 0; j < gDdr.count; ++j) {
                gDdr.addrs[j] = list[j].addr;
                const bool commit = (j + 1u == gDdr.count) || (list[j].vcd != list[j + 1u].vcd);
                for (unsigned i = 0; i < kDdrLevels; ++i) {
                    uint32_t data = commit ? 0x40000000u : 0u;
                    const uint32_t kbps = kCpuDdrKbps[i];
                    if (kbps) {
                        data |= 0x20000000u;
                        if (fixed[j]) {
                            if (kbps >= 10687500u) data |= 4u;
                        } else {
                            uint64_t peak = (static_cast<uint64_t>(kbps) * list[j].width) / busw[j];
                            peak = (peak * 1000ULL) / list[j].unit;
                            const uint32_t vote = peak > 0x3fffULL ? 0x3fffu : (peak ? static_cast<uint32_t>(peak) : 1u);
                            data |= (vote << 14) | vote;
                        }
                    }
                    gDdr.words[i][j] = data;
                }
            }
            ok = true;
        }
    }
    if (copy) IOFreeData(copy, kCmdDbSize);
    if (dbMap) dbMap->release();
    if (!ok) return false;

    IODeviceMemory *rscMem = IODeviceMemory::withRange(kRscBase, kRscSize);
    gDdr.rscMap = rscMem ? rscMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (rscMem) rscMem->release();
    gDdr.rscVa = gDdr.rscMap ? static_cast<uintptr_t>(gDdr.rscMap->getVirtualAddress()) : 0;
    gDdr.ready = (gDdr.rscVa != 0);
    gDdr.curLevel = 0;
    return gDdr.ready;
}

bool sendCpuDdrVote(unsigned level) {
    if (!gDdr.ready || !gDdr.rscVa || !gDdr.count || level >= kDdrLevels) return false;
    const QcomRscLayout layout = qcom_rsc_layout(rd32(gDdr.rscVa, 0u));
    const uint32_t bit = 1u << kOwnedTcs;
    const uint32_t own = kRscTcs + kOwnedTcs * layout.tcs_stride;

    PadPlatformGuard guard(PadPlatformResource::Rpmh);
    if (!guard) { ++gDdr.votesFail; return false; }

    const uint32_t irqEn = rd32(gDdr.rscVa, kRscTcs);
    if (irqEn == UINT32_MAX || (rd32(gDdr.rscVa, kRscTcs + layout.irq_status) & bit) ||
        rd32(gDdr.rscVa, own + layout.status) != 1u) {
        ++gDdr.votesFail;
        return false;
    }

    QcomRpmhWrite ops[32];
    unsigned n = qcom_rpmh_active_request(&layout, kOwnedTcs, gDdr.addrs, gDdr.words[level], gDdr.count, ops, 32u);
    if (!n) { ++gDdr.votesFail; return false; }

    wr32(gDdr.rscVa, kRscTcs, irqEn | bit);
    for (unsigned i = 0; i < n; ++i) wr32(gDdr.rscVa, kRscTcs + ops[i].offset, ops[i].value);
    bool done = false;
    for (unsigned i = 0; i < 3000u; ++i) {
        if ((rd32(gDdr.rscVa, kRscTcs + layout.irq_status) & bit) &&
            rd32(gDdr.rscVa, own + layout.status) == 1u) {
            done = true;
            break;
        }
        IODelay(10);
    }
    wr32(gDdr.rscVa, own + layout.control, 1u << 16);
    n = qcom_rpmh_finish(&layout, kOwnedTcs, ops, 32u);
    for (unsigned i = 0; i < n; ++i) wr32(gDdr.rscVa, kRscTcs + ops[i].offset, ops[i].value);
    wr32(gDdr.rscVa, own + layout.wait_for_cmpl, 0u);
    wr32(gDdr.rscVa, kRscTcs, (rd32(gDdr.rscVa, kRscTcs) & ~bit) | (irqEn & bit));

    if (done) {
        gDdr.curLevel = level;
        ++gDdr.votesOk;
    } else {
        ++gDdr.votesFail;
    }
    return done;
}

bool mapWindow(Window &w, uint64_t base) {
    IODeviceMemory *mem = IODeviceMemory::withRange(base, kWindowSize);
    w.map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (mem) mem->release();
    w.va = w.map ? static_cast<uintptr_t>(w.map->getVirtualAddress()) : 0;
    w.voted = -1;
    return w.va != 0;
}

void buildLevels(Window &w, Levels &l, bool filterTurbo) {
    l.count = 0;
    w.rawRows = 0;
    uint32_t prev = 0;
    for (unsigned i = 0; i < kLutEntries; ++i) {
        const uint32_t row = rd32(w.va, kRegFreqLut + i * 4);
        const uint32_t khz = lutKHz(row);
        if (!khz || (i > 0 && khz == prev)) break;
        w.rawRows = i + 1;
        prev = khz;
        if (filterTurbo && ((row >> 16) & 7) == 1) continue;
        if (gCapKHz && khz > gCapKHz) continue;
        unsigned at = l.count;
        while (at > 0 && l.khz[at - 1] > khz) {
            l.khz[at] = l.khz[at - 1];
            l.index[at] = l.index[at - 1];
            --at;
        }
        l.khz[at] = khz;
        l.index[at] = static_cast<uint8_t>(i);
        ++l.count;
    }
    // Fallback if turbo filtering removed every row (e.g., single-core cluster).
    if (!l.count && filterTurbo) {
        buildLevels(w, l, false);
        return;
    }
    if (gFloorKHz && l.count > 1) {
        unsigned first = 0;
        while (first + 1 < l.count && l.khz[first] < gFloorKHz) ++first;
        for (unsigned i = first; i < l.count; ++i) {
            l.khz[i - first] = l.khz[i];
            l.index[i - first] = l.index[i];
        }
        l.count -= first;
    }
    w.usableRows = l.count;
    w.minKHz = l.count ? l.khz[0] : 0;
    w.maxKHz = l.count ? l.khz[l.count - 1] : 0;
}

void setDomainLevel(unsigned d, unsigned at) {
    Window &w = gDomain[d];
    const uint32_t level = gLevels[d].index[at];
    wr32(w.va, kRegPerfState, level);
    const uint32_t dcvs = rd32(w.va, kRegDcvsCtrl);
    w.dcvsCtrl = dcvs;
    if (dcvs & 1) {
        for (unsigned c = 1; c < kDomainCpus[d]; ++c) {
            wr32(w.va, kRegPerfState + c * 4, level);
        }
    }
    w.voted = static_cast<int>(level);
    w.votedKHz = gLevels[d].khz[at];
}

void setL3Level(unsigned at) {
    if (!gL3.va || at >= gL3Levels.count) return;
    const uint32_t level = gL3Levels.index[at];
    if (gL3.voted == static_cast<int>(level)) return;
    wr32(gL3.va, kRegL3Vote, level);
    gL3.voted = static_cast<int>(level);
    gL3.votedKHz = gL3Levels.khz[at];
}

void initEnabledWindows(bool applyStaticVote) {
    for (unsigned d = 0; d < kDomains; ++d) {
        Window &w = gDomain[d];
        if (!w.va || !(rd32(w.va, kRegEnable) & 1)) continue;
        if (!w.usableRows) {
            w.preKHz = (rd32(w.va, kRegDomainState) & 0xff) * kXoKHz;
            w.dcvsCtrl = rd32(w.va, kRegDcvsCtrl);
            // Multi-core clusters skip 1-core-only turbo rows; 1-core Prime cluster keeps all rows.
            buildLevels(w, gLevels[d], kDomainCpus[d] > 1);
        }
        if (applyStaticVote && w.voted < 0 && gLevels[d].count) {
            setDomainLevel(d, gLevels[d].count - 1);
        }
    }
    if (gL3.va && (rd32(gL3.va, kRegEnable) & 1)) {
        if (!gL3.usableRows) {
            buildLevels(gL3, gL3Levels, false);
        }
        if (applyStaticVote && gL3.voted < 0 && gL3Levels.count) {
            setL3Level(gL3Levels.count - 1);
        }
    }
}

void governorThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "caihong-cpufreq");
    if (&armcpu_pad_sgi_probe) {
        armcpu_pad_sgi_probe(nullptr, 0);
    }
    uint64_t lastIdle[kCpus] = {};
    uint64_t lastT = mach_absolute_time();
    for (unsigned c = 0; c < kCpus; ++c) {
        lastIdle[c] = opd2404_cpu_idle_mach ? opd2404_cpu_idle_mach(static_cast<int>(c)) : 0;
    }
    unsigned cur[kDomains] = {};
    unsigned down[kDomains] = {};
    bool ready[kDomains] = {};
    bool l3Ready = false;
    unsigned curL3 = 0;
    unsigned downL3 = 0;
    bool ddrInitTried = false;
    unsigned downDdr = 0;

    uint64_t frameAbs = 0, frameEnd = 0;
    uint64_t gameHoldAbs = 0, gameEnd = 0;
    nanoseconds_to_absolutetime(static_cast<uint64_t>(gFrameMs) * 1000000ull, &frameAbs);
    nanoseconds_to_absolutetime(600000000ull, &gameHoldAbs);
    uint32_t submits = &native_adreno_method_stats
        ? (native_adreno_method_stats[5][0] + native_adreno_method_stats[19][0] + native_adreno_method_stats[21][0])
        : 0;
    uint32_t recent = 0;
    uint64_t subWinNs = 0;
    uint32_t subWinCount = 0;

    uint64_t winNs = 0;
    uint64_t khzNs[kDomains] = {};
    uint64_t busyNs[kDomains] = {};
    uint32_t changes[kDomains] = {};
    bool fastPoll = false;
    unsigned thermTick = 0;
    uint64_t ewmaBusy[kDomains] = {};
    uint8_t highStreak[kDomains] = {};

    for (;;) {
        IOSleep(fastPoll ? 8 : 16);
        // Refresh TSENS every ~250 ms so CPU thermal throttling responds rapidly before
        // SM8650 hardware critical shutdown (~110-115 C) can pull PS_HOLD low.
        if ((++thermTick & 15u) == 0u && opd2404_thermal_sample) {
            opd2404_thermal_sample();
        }
        int32_t domTempMc[kDomains] = {0, 0, 0, 0};
        int32_t maxCpuTempMc = 0;
        if (&opd2404_thermal_now) {
            for (unsigned d = 0; d < kDomains; ++d) {
                const int32_t tmc = __atomic_load_n(&opd2404_thermal_now[d], __ATOMIC_RELAXED);
                if (tmc > 0 && tmc < 150000) {
                    domTempMc[d] = tmc;
                    if (tmc > maxCpuTempMc) maxCpuTempMc = tmc;
                }
            }
            const int32_t cpuss = __atomic_load_n(&opd2404_thermal_now[4], __ATOMIC_RELAXED);
            if (cpuss > maxCpuTempMc && cpuss < 150000) maxCpuTempMc = cpuss;
        }
        const uint64_t t = mach_absolute_time();
        const uint64_t dt = t - lastT;
        lastT = t;
        if (!dt) continue;

        uint64_t ns = 0;
        absolutetime_to_nanoseconds(dt, &ns);
        winNs += ns;

        if (frameAbs && &native_adreno_method_stats) {
            const uint32_t now = native_adreno_method_stats[5][0] + native_adreno_method_stats[19][0] + native_adreno_method_stats[21][0];
            const uint32_t delta = now - submits;
            recent = ((recent << 1) | (delta != 0u ? 1u : 0u)) & 15u;
            if (delta != 0u) {
                frameEnd = t + frameAbs;
                subWinCount += delta;
            }
            submits = now;
            subWinNs += ns;
            if (subWinCount >= 6u) {
                // >= 6 GPU submits inside <= 250 ms (>= 24 submits/s: real 3D gaming / heavy GPU).
                // Occasional WindowServer cursor/clock redraws (1-4 submits/s during 7-Zip/Geekbench CPU)
                // never trip activeGaming, preserving full 3.30 GHz + 2035 MHz L3 + 16.5 GB/s DDR!
                gameEnd = t + gameHoldAbs;
                subWinNs = 0;
                subWinCount = 0;
            } else if (subWinNs >= 250000000ull) {
                subWinNs = 0;
                subWinCount = 0;
            }
        }
        const bool framing = t < frameEnd;
        const bool activeGaming = t < gameEnd;
        if (framing) __atomic_fetch_add(&gFrameWindows, 1u, __ATOMIC_RELAXED);

        uint64_t busy[kDomains] = {};
        for (unsigned c = 0; c < kCpus; ++c) {
            const uint64_t idle = opd2404_cpu_idle_mach ? opd2404_cpu_idle_mach(static_cast<int>(c)) : 0;
            const uint64_t di = idle - lastIdle[c];
            lastIdle[c] = idle;
            const uint64_t b = di >= dt ? 0 : (dt - di) * 1000 / dt;
            const unsigned d = kCpuDomain[c];
            if (b > busy[d]) busy[d] = b;
        }
        for (unsigned d = 0; d < kDomains; ++d) {
            if (busy[d] >= 880) {
                if (highStreak[d] < 8) ++highStreak[d];
            } else {
                highStreak[d] = 0;
            }
            // PELT-like EWMA utilization (~32-48 ms time constant) ignores single-tick
            // 8-16 ms idle wakeups that previously pinned d3=3.15 GHz, L3=2035 MHz and
            // DDR=16.5 GB/s+ACV, while fast-attacking in ~24-32 ms on sustained 100% CPU load.
            if (highStreak[d] >= 2) {
                ewmaBusy[d] = (ewmaBusy[d] + busy[d] * 3u) / 4u;
            } else {
                ewmaBusy[d] = (ewmaBusy[d] * 3u + busy[d]) / 4u;
            }
        }

        uint64_t maxPBusy = 0;
        for (unsigned d = 1; d < kDomains; ++d) {
            if (ewmaBusy[d] > maxPBusy) maxPBusy = ewmaBusy[d];
        }
        const unsigned downHold = activeGaming ? 12u : (fastPoll ? 5u : 3u);
        IOLockLock(gLock);
        for (unsigned d = 0; d < kDomains; ++d) {
            const uint64_t effBusy = ewmaBusy[d];
            gCurBusyPm[d] = static_cast<uint32_t>(effBusy);
            Window &w = gDomain[d];
            if (!w.va || !(rd32(w.va, kRegEnable) & 1)) continue;
            Levels &l = gLevels[d];
            if (!ready[d]) {
                if (!w.usableRows) {
                    w.preKHz = (rd32(w.va, kRegDomainState) & 0xff) * kXoKHz;
                    w.dcvsCtrl = rd32(w.va, kRegDcvsCtrl);
                    buildLevels(w, l, kDomainCpus[d] > 1);
                }
                if (!l.count) continue;
                cur[d] = l.count - 1;
                setDomainLevel(d, cur[d]);
                ready[d] = true;
            }

            // Per-cluster independent DVFS at SM8650's low-voltage efficiency knee:
            // Each cluster scales from its own utilization (target ~78%, utilMul=128) so
            // lightly-loaded clusters (e.g. X4 d2 @ 25% busy, d1 @ 42% busy) stay in the
            // ~1.55-1.75 GHz low-voltage band instead of burning ~1.0V at 2.55-2.75 GHz,
            // while any busy cluster ramps immediately up to kGameMaxKHz to lock 60.0 FPS.
            // Pure CPU workloads (!activeGaming) remain completely uncapped.
            unsigned want = l.count - 1;
            const uint64_t effLoad = effBusy;
            const uint64_t maxJumpBusy = 820u;
            if (effLoad < maxJumpBusy) {
                const uint64_t utilMul = activeGaming ? ((d == 2) ? 138u : 128u) : 125u;
                const uint64_t need = static_cast<uint64_t>(l.khz[cur[d]]) * effLoad * utilMul / 100000;
                want = 0;
                while (want + 1 < l.count && l.khz[want] < need) ++want;
            }
            if (effBusy >= 500 && cur[d] < l.count) {
                const uint32_t stateKHz = (rd32(w.va, kRegDomainState) & 0xff) * kXoKHz;
                gThrottleBusy[d] = gThrottleBusy[d] + 1;
                if (stateKHz && stateKHz * 5 < l.khz[cur[d]] * 4) {
                    gThrottleHits[d] = gThrottleHits[d] + 1;
                    const uint32_t stateMHz = stateKHz / 1000;
                    if (!gThrottleMinMHz[d] || stateMHz < gThrottleMinMHz[d]) gThrottleMinMHz[d] = stateMHz;
                }
            }
            if (framing) {
                uint32_t floorKHz = static_cast<uint32_t>(
                    (static_cast<uint64_t>(l.khz[l.count - 1]) * gFramePct) / 100u);
                if (activeGaming && maxPBusy >= 350) {
                    // SM8650 low-voltage efficiency knee landing pad: keeps 3-core d3 (A720)
                    // at 2035 MHz (~0.74V, avoiding the 2.6+ GHz +1.5W cliff) while giving
                    // single-core X4 (d2) 1958 MHz high-IPC headroom for Unity's main thread.
                    static constexpr uint32_t kGameFloorKHz[kDomains] = {
                        1056000u, 1555200u, 1958400u, 2035200u
                    };
                    if (d > 0 || effBusy >= 350) {
                        if (floorKHz < kGameFloorKHz[d]) floorKHz = kGameFloorKHz[d];
                    }
                } else if (activeGaming && d > 0 && effBusy >= 500) {
                    const uint32_t midKHz = static_cast<uint32_t>(
                        (static_cast<uint64_t>(l.khz[l.count - 1]) * 45u) / 100u);
                    if (floorKHz < midKHz) floorKHz = midKHz;
                }
                while (want + 1 < l.count && l.khz[want] < floorKHz) {
                    ++want;
                }
            }
            if (activeGaming && l.count > 1) {
                // Keep multi-core A720 clusters (d1/d3) below the 2.7+ GHz voltage cliff while
                // allowing single-core X4 (d2) up to 2.75 GHz for Unity main-thread spikes.
                static constexpr uint32_t kGameMaxKHz[kDomains] = {
                    1804800u, 2553600u, 2745600u, 2553600u
                };
                unsigned gMax = 0;
                while (gMax + 1 < l.count && l.khz[gMax + 1] <= kGameMaxKHz[d]) ++gMax;
                if (want > gMax) want = gMax;
            }
            // Anti-LMh + GPU thermal-budget-sharing curve aligned with stock OPD2404:
            // During active 3D gaming (activeGaming == true), keep CPU in SM8650's peak-efficiency
            // V/F knee above 82-84 C so total SoC stays cool without triggering CPU LMh
            // (480-729 MHz clamp) or GPU BCL, letting Adreno 750 hold 60 FPS.
            // Pure CPU benchmarks (!activeGaming: 7-Zip, Geekbench CPU, llama CPU) keep full turbo <89 C.
            const int32_t effTempMc = (domTempMc[d] > maxCpuTempMc - 4000) ? domTempMc[d] : (maxCpuTempMc - 4000);
            if (l.count > 1) {
                unsigned capPct = 100u;
                if (activeGaming) {
                    if (d == 2) {
                        if (effTempMc >= 94000) capPct = 36u;
                        else if (effTempMc >= 90000) capPct = 44u;
                        else if (effTempMc >= 86000) capPct = 52u;
                        else if (effTempMc >= 82000) capPct = 62u;
                    } else if (effTempMc >= 84000) {
                        if (effTempMc >= 98000) { capPct = 32u; }
                        else if (effTempMc >= 94000) { capPct = (d == 0) ? 45u : 48u; }
                        else if (effTempMc >= 90000) { capPct = (d == 0) ? 54u : 56u; }
                        else if (effTempMc >= 87000) { capPct = (d == 0) ? 62u : 64u; }
                        else { capPct = (d == 0) ? 72u : 74u; }
                    }
                } else {
                    if (d == 2) {
                        if (effTempMc >= 99000) capPct = 35u;
                        else if (effTempMc >= 95000) capPct = 55u;
                        else if (effTempMc >= 92000) capPct = 66u;
                        else if (effTempMc >= 89000) capPct = 75u;
                        else if (effTempMc >= 86000) capPct = 82u;
                    } else if (effTempMc >= 89000) {
                        if (effTempMc >= 102000) capPct = 25u;
                        else if (effTempMc >= 99000) capPct = 50u;
                        else if (effTempMc >= 95000) capPct = 70u;
                        else if (effTempMc >= 92000) capPct = 82u;
                        else capPct = 92u;
                    }
                }
                if (capPct < 100u) {
                    const uint32_t capKHz = static_cast<uint32_t>(
                        (static_cast<uint64_t>(l.khz[l.count - 1]) * capPct) / 100u);
                    unsigned maxIdx = 0;
                    while (maxIdx + 1 < l.count && l.khz[maxIdx + 1] <= capKHz) ++maxIdx;
                    if (want > maxIdx) want = maxIdx;
                }
            }
            if (want > cur[d]) {
                cur[d] = want;
                down[d] = 0;
                setDomainLevel(d, want);
                ++changes[d];
            } else if (want < cur[d]) {
                if (++down[d] >= downHold) {
                    cur[d] = want;
                    down[d] = 0;
                    setDomainLevel(d, want);
                    ++changes[d];
                }
            } else {
                down[d] = 0;
            }
            khzNs[d] += static_cast<uint64_t>(l.khz[cur[d]]) / 1000 * ns;
            busyNs[d] += busy[d] * ns / 10;
        }
        fastPoll = framing || maxPBusy >= 500;
        const uint64_t avgPBusy = (ewmaBusy[1] * 2u + ewmaBusy[2] + ewmaBusy[3] * 3u) / 6u;
        const uint64_t blendedPBusy = (avgPBusy > maxPBusy / 2u) ? avgPBusy : (maxPBusy / 2u);
        // Sustained 1T/8T pure-CPU load (7-Zip -mmt1 / Geekbench / llama CPU) gets full L3/DDR;
        // desktop idle and gaming scale proportionally from smoothed blended P-core utilization.
        const uint64_t busPBusy = (!activeGaming && maxPBusy >= 820u) ? maxPBusy : blendedPBusy;

        // Dynamic L3 scaling: full L3 under sustained heavy P-core load; otherwise scale smoothly.
        if (gL3.va && (rd32(gL3.va, kRegEnable) & 1)) {
            if (!l3Ready) {
                if (!gL3.usableRows) buildLevels(gL3, gL3Levels, false);
                if (gL3Levels.count) {
                    curL3 = gL3Levels.count - 1;
                    setL3Level(curL3);
                    l3Ready = true;
                }
            }
            if (l3Ready && gL3Levels.count) {
                unsigned wantL3 = gL3Levels.count - 1;
                if (busPBusy < 820) {
                    wantL3 = static_cast<unsigned>(busPBusy * (gL3Levels.count - 1) / 820);
                    if (activeGaming && wantL3 < (gL3Levels.count - 1) / 3) {
                        wantL3 = (gL3Levels.count - 1) / 3;
                    }
                }
                if (activeGaming && gL3Levels.count > 8) {
                    // During active gaming, cap L3 at 1344 MHz (1152 MHz >= 78 C) so L3 voltage
                    // stays in SM8650's efficiency knee; pure CPU (!activeGaming) keeps 2035 MHz.
                    unsigned maxGameL3 = 0;
                    const uint32_t l3CapKHz = maxCpuTempMc >= 78000 ? 1152000u : 1344000u;
                    while (maxGameL3 + 1 < gL3Levels.count && gL3Levels.khz[maxGameL3 + 1] <= l3CapKHz) {
                        ++maxGameL3;
                    }
                    if (wantL3 > maxGameL3) wantL3 = maxGameL3;
                }
                if (wantL3 > curL3) {
                    curL3 = wantL3;
                    downL3 = 0;
                    setL3Level(curL3);
                } else if (wantL3 < curL3) {
                    if (++downL3 >= 6) {
                        curL3 = wantL3;
                        downL3 = 0;
                        setL3Level(curL3);
                    }
                } else {
                    downL3 = 0;
                }
            }
        }
        IOLockUnlock(gLock);

        // CPU-side LLCC (SH0) + LPDDR5X (MC0) + ACV RPMh BCM dynamic voting.
        // Without this, pure CPU workloads starve at the GPU DCVS idle floor (231 MHz / 2.1 GB/s).
        if (gDdrEnable) {
            if (!ddrInitTried) {
                ddrInitTried = true;
                initCpuDdrVoter();
            }
            if (gDdr.ready) {
                unsigned wantDdr = 0u;
                if (activeGaming) {
                    // GPU DCVS independently votes DDR bandwidth for GPU traffic via RPMh BCM;
                    // CPU DDR vote only covers CPU cache-miss bandwidth (lvl 2..4 = 3.0..6.67 GB/s/ch).
                    wantDdr = (busPBusy >= 700u) ? 4u : ((busPBusy >= 480u) ? 3u : 2u);
                } else if (busPBusy >= 820u) {
                    wantDdr = kDdrLevels - 1u;  // 16.5 GB/s/ch + ACV perfmode (7-Zip / Geekbench / llama CPU)
                } else if (busPBusy >= 220u) {
                    wantDdr = 2u + static_cast<unsigned>((busPBusy - 220u) * (kDdrLevels - 3u) / 600u);
                    if (wantDdr >= kDdrLevels) wantDdr = kDdrLevels - 1u;
                } else if (busPBusy >= 90u || ewmaBusy[0] >= 550u) {
                    wantDdr = 2u;  // 3.0 GB/s/ch light active floor
                }
                if (maxCpuTempMc >= 99000 && wantDdr > 4u) wantDdr = 4u;
                else if (maxCpuTempMc >= 95000 && wantDdr > 6u) wantDdr = 6u;

                if (wantDdr > gDdr.curLevel) {
                    downDdr = 0u;
                    sendCpuDdrVote(wantDdr);
                } else if (wantDdr < gDdr.curLevel) {
                    if (++downDdr >= (fastPoll ? 16u : 8u)) {
                        downDdr = 0u;
                        sendCpuDdrVote(wantDdr);
                    }
                } else {
                    downDdr = 0u;
                }
            }
        }

        if (winNs >= 10000000000ull) {
            for (unsigned d = 0; d < kDomains; ++d) {
                gGovChanges[d] = changes[d];
                gGovMeanMHz[d] = static_cast<uint32_t>(khzNs[d] / winNs);
                gGovMeanBusy[d] = static_cast<uint32_t>(busyNs[d] / winNs);
                changes[d] = 0;
                khzNs[d] = 0;
                busyNs[d] = 0;
            }
            winNs = 0;
        }
    }
}
}  // namespace

extern "C" void opd2404_cpufreq_start(void) {
    unsigned expected = 0;
    if (!__atomic_compare_exchange_n(&gStarted, &expected, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;

    unsigned mode = 4, capMHz = 0, minMHz = 0, frameMs = 300, framePct = 35, ddrEn = 1;
    PE_parse_boot_argn("opd2404-cpufreq", &mode, sizeof(mode));
    PE_parse_boot_argn("opd2404-cpufreq-cap", &capMHz, sizeof(capMHz));
    PE_parse_boot_argn("opd2404-cpufreq-min", &minMHz, sizeof(minMHz));
    PE_parse_boot_argn("opd2404-cpufreq-frame-ms", &frameMs, sizeof(frameMs));
    PE_parse_boot_argn("opd2404-cpufreq-frame-pct", &framePct, sizeof(framePct));
    PE_parse_boot_argn("opd2404-cpufreq-ddr", &ddrEn, sizeof(ddrEn));

    gMode = mode;
    gDdrEnable = ddrEn ? 1u : 0u;
    gCapKHz = capMHz * 1000u;
    gFloorKHz = minMHz * 1000u;
    gFrameMs = frameMs;
    gFramePct = framePct > 100 ? 100 : framePct;
    if (!gMode) return;

    gLock = IOLockAlloc();
    if (!gLock) return;
    gStage = 1;
    for (unsigned d = 0; d < kDomains; ++d) mapWindow(gDomain[d], kDomainBase[d]);
    mapWindow(gL3, kL3Base);

    IOLockLock(gLock);
    initEnabledWindows(gMode == 3);
    gStage = 2;
    IOLockUnlock(gLock);

    if (gMode >= 4 && opd2404_cpu_idle_mach) {
        thread_t thread = THREAD_NULL;
        if (kernel_thread_start(governorThread, nullptr, &thread) == KERN_SUCCESS) {
            thread_deallocate(thread);
            gStage = 3;
        }
    }
}

extern "C" unsigned opd2404_cpufreq_report(char *out, size_t room) {
    if (!gLock || !room) return 0;
    IOLockLock(gLock);
    size_t used = 0;
    int n = snprintf(out, room, "OPD2404 cpufreq: mode=%u stage=%u frame_win=%u\n",
                     gMode, gStage, gFrameWindows);
    if (n > 0 && static_cast<size_t>(n) < room) used += static_cast<size_t>(n);
    for (unsigned d = 0; d < kDomains && used + 1 < room; ++d) {
        const Window &w = gDomain[d];
        if (!w.va) {
            n = snprintf(out + used, room - used, "  d%u: nomap\n", d);
        } else {
            const uint32_t en = rd32(w.va, kRegEnable) & 1;
            const uint32_t stateMHz = (rd32(w.va, kRegDomainState) & 0xff) * kXoKHz / 1000;
            const uint32_t perf = rd32(w.va, kRegPerfState);
            n = snprintf(out + used, room - used,
                         "  d%u(cpus=%u): en=%u state=%uMHz vote=%d@%uMHz pre=%uMHz lut=%u/%u(%u..%uMHz) perf=%u dcvs=%#x busy=%upm avg=%uMHz/%u%% chg=%u thr=%u/%u(min=%u)\n",
                         d, kDomainCpus[d], en, stateMHz, w.voted, w.votedKHz / 1000, w.preKHz / 1000,
                         w.usableRows, w.rawRows, w.minKHz / 1000, w.maxKHz / 1000, perf, w.dcvsCtrl,
                         gCurBusyPm[d], gGovMeanMHz[d], gGovMeanBusy[d], gGovChanges[d],
                         gThrottleHits[d], gThrottleBusy[d], gThrottleMinMHz[d]);
        }
        if (n > 0 && static_cast<size_t>(n) < room - used) used += static_cast<size_t>(n);
    }
    if (used + 1 < room) {
        if (!gL3.va) {
            n = snprintf(out + used, room - used, "  L3: nomap\n");
        } else {
            const uint32_t en = rd32(gL3.va, kRegEnable) & 1;
            n = snprintf(out + used, room - used, "  L3: en=%u vote=%d@%uMHz lut=%u/%u(%u..%uMHz)\n",
                         en, gL3.voted, gL3.votedKHz / 1000, gL3.usableRows, gL3.rawRows,
                         gL3.minKHz / 1000, gL3.maxKHz / 1000);
        }
        if (n > 0 && static_cast<size_t>(n) < room - used) used += static_cast<size_t>(n);
    }
    if (used + 1 < room) {
        n = snprintf(out + used, room - used,
                     "  DDR/LLCC: en=%u ready=%u cnt=%u lvl=%u/%u kbps=%u votes=%u fail=%u sh0=%#x mc0=%#x acv=%#x\n",
                     gDdrEnable, gDdr.ready ? 1u : 0u, gDdr.count, gDdr.curLevel, kDdrLevels - 1u,
                     gDdr.curLevel < kDdrLevels ? kCpuDdrKbps[gDdr.curLevel] : 0u,
                     gDdr.votesOk, gDdr.votesFail, gDdr.sh0.addr, gDdr.mc0.addr, gDdr.acv.addr);
        if (n > 0 && static_cast<size_t>(n) < room - used) used += static_cast<size_t>(n);
    }
    IOLockUnlock(gLock);
    return static_cast<unsigned>(used);
}
