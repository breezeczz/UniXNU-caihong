// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2404 Dual SC8547A Charge-Pump / VOOCPHY I2C Controller (Master SE2 @ 0x988000, Slave SE0 @ 0x980000).
// Matches stock oplus_chg_v2.ko sc8547_voocphy_hw_setting(SETTING_REASON_PDQC) and
// sc8547_slave_hw_setting(SETTING_REASON_PDQC) so PM8550B 9V PD/QC negotiation never trips SC8547A OVP
// or conflicts with VOOCPHY D+/D- lines.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/libkern.h>
#include <stdint.h>
#include "GeniI2c.h"
#include "PadQupSerialVote.h"

namespace {

// SM8650 (OPD2404) stock FDT + gcc-pineapple.c constants for QUP I2C Hub SE2 (Master) and SE0 (Slave)
constexpr uint64_t kGcc = 0x00100000ULL;
constexpr uint64_t kTlmm = 0x0f100000ULL;
constexpr uint64_t kSe[2] = { 0x00988000ULL, 0x00980000ULL }; // [0]=Master (SE2), [1]=Slave (SE0)
constexpr uint64_t kSeSize = 0x4000ULL;
constexpr uint8_t kSc8547Addr = 0x6fu;

// GCC_QUPV3_I2C_S_AHB (BIT 7), CORE (BIT 8), S0 (BIT 10, 0x17004/0x17008), S2 (BIT 12, 0x1703c/0x17040)
constexpr uint32_t kGccVoteOff = 0x52008u;
constexpr uint32_t kGccVoteBits = (1u << 7) | (1u << 8) | (1u << 10) | (1u << 12);
constexpr uint32_t kGccRcg[2] = { 0x17040u, 0x17008u };
constexpr uint32_t kGccHalts[4] = { 0x23000u, 0x23004u, 0x1703cu, 0x17004u };

// GENI I2C Hub 400 kHz timing from stock i2c-msm-geni.ko (verified on OPD2404 PadAudio.cpp)
constexpr uint32_t kHubClkCfg = (2u << 4) | 1u;                      // 0x21
constexpr uint32_t kHubSclCounters = (7u << 20) | (10u << 10) | 24u; // 0x00702818

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
};

struct Sc8547State {
    IOLock *lock = nullptr;
    Region gcc17, gcc23, gccVote;
    Region pins[4];
    Region se[2];
    GeniI2c bus[2];
    bool initialized = false;
    bool ready = false;
    bool present[2] = {};
    uint8_t devId[2] = {};
    uint8_t reg04[2] = {};
    uint8_t reg07[2] = {};
    uint8_t reg2b[2] = {};
    uint32_t pdqcCalls = 0;
    uint32_t i2cFail = 0;
    int stage = 0;
};

Sc8547State gSc;

bool mapRegion(uint64_t phys, uint64_t length, Region &region)
{
    IODeviceMemory *memory = IODeviceMemory::withRange(phys, length);
    if (!memory) return false;
    region.keep = OSSharedPtr<IOMemoryMap>(memory->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
    memory->release();
    region.va = region.keep ? static_cast<uintptr_t>(region.keep->getVirtualAddress()) : 0;
    return region.va != 0;
}

inline uint32_t rd32(uintptr_t base, uint32_t reg) { return *reinterpret_cast<volatile uint32_t *>(base + reg); }
inline void wr32(uintptr_t base, uint32_t reg, uint32_t value)
{
    *reinterpret_cast<volatile uint32_t *>(base + reg) = value;
    __asm__ volatile("dsb sy" ::: "memory");
}

uint32_t ioRd(void *ctx, uint32_t reg) { return rd32(reinterpret_cast<uintptr_t>(ctx), reg); }
void ioWr(void *ctx, uint32_t reg, uint32_t value)
{
    if (reg == GENI_SE_IRQ_EN) value &= ~GENI_SE_M_IRQ_EN;
    wr32(reinterpret_cast<uintptr_t>(ctx), reg, value);
}

int geniPoll(GeniI2c &g)
{
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        for (unsigned i = 0; i < 4000; ++i) {
            const int r = geni_i2c_poll(&g);
            if (r == GeniDone) return 0;
            if (r == GeniFailed) { ++gSc.i2cFail; return -1; }
            IODelay(10);
        }
        if (geni_i2c_timeout(&g) == GeniDone) return 0;
    }
    ++gSc.i2cFail;
    return -2;
}

bool scReadReg(unsigned idx, uint8_t reg, uint8_t &val)
{
    if (idx >= 2 || !gSc.se[idx].va) return false;
    if (geni_i2c_start_read(&gSc.bus[idx], reg) != 0) { ++gSc.i2cFail; return false; }
    if (geniPoll(gSc.bus[idx]) != 0) return false;
    val = gSc.bus[idx].data;
    return true;
}

bool scWriteReg(unsigned idx, uint8_t reg, uint8_t val)
{
    if (idx >= 2 || !gSc.se[idx].va) return false;
    if (geni_i2c_start_write(&gSc.bus[idx], reg, val) != 0) { ++gSc.i2cFail; return false; }
    return geniPoll(gSc.bus[idx]) == 0;
}

bool setupPins()
{
    // Master SE2: gpio68 (SDA), gpio69 (SCL); Slave SE0: gpio64 (SDA), gpio65 (SCL).
    // Stock FDT: function i2chub0_se{0,2} = mux 1, 2 mA drive (0<<6), internal pull-up (3).
    const unsigned i2cPins[4] = { 68, 69, 64, 65 };
    for (unsigned i = 0; i < 4; ++i) {
        if (!mapRegion(kTlmm + static_cast<uint64_t>(i2cPins[i]) * 0x1000ULL, 0x1000, gSc.pins[i]))
            return false;
        wr32(gSc.pins[i].va, 0, (1u << 2) | 3u);
    }
    return true;
}

bool setupClocks()
{
    if (!mapRegion(kGcc + 0x17000ULL, 0x1000, gSc.gcc17) ||
        !mapRegion(kGcc + 0x23000ULL, 0x1000, gSc.gcc23) ||
        !mapRegion(kGcc + 0x52000ULL, 0x1000, gSc.gccVote))
        return false;

    for (uint32_t rcg : kGccRcg) {
        const uint32_t off = rcg & 0xfffu;
        wr32(gSc.gcc17.va, off + 4u, 0u); // 19.2 MHz BI_TCXO
        wr32(gSc.gcc17.va, off, rd32(gSc.gcc17.va, off) | 1u);
        for (unsigned i = 0; i < 1000 && (rd32(gSc.gcc17.va, off) & 1u); ++i) IODelay(5);
    }

    auto *voteReg = reinterpret_cast<volatile uint32_t *>(gSc.gccVote.va + (kGccVoteOff & 0xfffu));
    if (padUpdateQupSerialVotes(voteReg, kGccVoteBits, kGccVoteBits) == UINT32_MAX) return false;

    bool ok = false;
    for (unsigned i = 0; i < 2000 && !ok; ++i) {
        ok = true;
        for (uint32_t reg : kGccHalts) {
            const uintptr_t page = ((reg >> 12) == 0x23u) ? gSc.gcc23.va : gSc.gcc17.va;
            const uint32_t v = rd32(page, reg & 0xfffu);
            if ((v & (1u << 31)) && !(v & 2u)) ok = false;
        }
        if (!ok) IODelay(10);
    }
    return ok;
}

bool setupBus(unsigned b)
{
    if (!mapRegion(kSe[b], kSeSize, gSc.se[b])) return false;
    const uintptr_t se = gSc.se[b].va;
    const uint32_t proto = (rd32(se, GENI_FW_REVISION) >> 8) & 0xffu;
    if (proto != GENI_PROTO_I2C) return false;

    wr32(se, 0x28u, rd32(se, 0x28u) | 0x7fu);   // GENI_CGC_CTRL
    wr32(se, 0xe30u, rd32(se, 0xe30u) | 0xfu);  // SE_DMA_GENERAL_CFG
    wr32(se, 0x24u, 0x7fu);                     // GENI_OUTPUT_CTRL
    wr32(se, 0x20u, 1u);                        // GENI_FORCE_DEFAULT_REG
    wr32(se, 0xe18u, 0u);                       // SE_GSI_EVENT_EN
    wr32(se, GENI_SE_IRQ_EN, rd32(se, GENI_SE_IRQ_EN) & ~GENI_SE_M_IRQ_EN);
    wr32(se, GENI_CLK_CFG, kHubClkCfg);
    wr32(se, GENI_SCL_COUNTERS, kHubSclCounters);

    const GeniIo io = { ioRd, ioWr, reinterpret_cast<void *>(se) };
    uint32_t cfg = 0;
    return geni_i2c_prepare(&gSc.bus[b], &io, kSc8547Addr, &cfg) == 0;
}

void refreshRegsLocked(unsigned idx)
{
    if (!gSc.present[idx]) return;
    scReadReg(idx, 0x04u, gSc.reg04[idx]);
    scReadReg(idx, 0x07u, gSc.reg07[idx]);
    scReadReg(idx, 0x2bu, gSc.reg2b[idx]);
}

bool applyPdqcLocked()
{
    bool any = false;
    // Master SC8547A (oplus_chg_v2.ko sc8547_voocphy_hw_setting case 5 = SETTING_REASON_PDQC)
    // ovp_reg from OPD2404 stock FDT = 0x36 (12V VAC/VBUS OVP), VOOCPHY off (0x2b = 0x00).
    if (gSc.present[0]) {
        bool ok = scWriteReg(0, 0x00u, 0x2eu) &&
                  scWriteReg(0, 0x04u, 0x36u) &&
                  scWriteReg(0, 0x02u, 0x01u) &&
                  scWriteReg(0, 0x07u, 0x04u) &&
                  scWriteReg(0, 0x09u, 0x10u) &&
                  scWriteReg(0, 0x11u, 0x00u) &&
                  scWriteReg(0, 0x2bu, 0x00u);
        refreshRegsLocked(0);
        any = any || ok;
    }
    // Slave SC8547A (oplus_chg_v2.ko sc8547_slave_hw_setting case 5 = SETTING_REASON_PDQC)
    if (gSc.present[1]) {
        bool ok = scWriteReg(1, 0x02u, 0x01u) &&
                  scWriteReg(1, 0x04u, 0x36u) &&
                  scWriteReg(1, 0x07u, 0x05u) &&
                  scWriteReg(1, 0x09u, 0x00u) &&
                  scWriteReg(1, 0x11u, 0x00u) &&
                  scWriteReg(1, 0x2bu, 0x00u);
        refreshRegsLocked(1);
        any = any || ok;
    }
    ++gSc.pdqcCalls;
    return any;
}

void initLocked()
{
    if (gSc.initialized) return;
    gSc.initialized = true;
    gSc.stage = 1;
    if (!setupPins()) { gSc.stage = -1; return; }
    gSc.stage = 2;
    if (!setupClocks()) { gSc.stage = -2; return; }
    gSc.stage = 3;

    unsigned found = 0;
    for (unsigned i = 0; i < 2; ++i) {
        if (!setupBus(i)) continue;
        uint8_t id = 0;
        // SC8547A device ID register is 0x31 (or 0x36 on SC8547D) — read 0x31 first.
        if (scReadReg(i, 0x31u, id)) {
            gSc.present[i] = true;
            gSc.devId[i] = id;
            refreshRegsLocked(i);
            ++found;
        }
    }
    if (!found) { gSc.stage = -3; return; }
    gSc.ready = true;
    gSc.stage = 4;
    // Apply safe PD/QC OVP unlock on boot (matches Android init + SETTING_REASON_PDQC).
    applyPdqcLocked();
}

} // namespace

extern "C" bool opd2404_sc8547_init(void)
{
    if (!gSc.lock) {
        IOLock *l = IOLockAlloc();
        if (!l) return false;
        IOLock *expected = nullptr;
        if (!__atomic_compare_exchange_n(&gSc.lock, &expected, l, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            IOLockFree(l);
        }
    }
    IOLockLock(gSc.lock);
    initLocked();
    const bool ok = gSc.ready;
    IOLockUnlock(gSc.lock);
    return ok;
}

extern "C" bool opd2404_sc8547_set_pdqc_config(void)
{
    if (!gSc.lock && !opd2404_sc8547_init()) return false;
    IOLockLock(gSc.lock);
    if (!gSc.initialized) initLocked();
    const bool ok = gSc.ready ? applyPdqcLocked() : false;
    IOLockUnlock(gSc.lock);
    return ok;
}

extern "C" unsigned opd2404_sc8547_report(char *out, size_t room)
{
    if (!out || !room) return 0;
    if (!gSc.lock) {
        const int n = snprintf(out, room, "sc8547=uninit");
        return n > 0 && static_cast<size_t>(n) < room ? static_cast<unsigned>(n) : 0;
    }
    IOLockLock(gSc.lock);
    const int n = snprintf(out, room,
        "sc8547: st=%d m=%u(id=0x%02x,r04=0x%02x,r07=0x%02x,r2b=0x%02x) "
        "s=%u(id=0x%02x,r04=0x%02x,r07=0x%02x,r2b=0x%02x) pdqc=%u fail=%u",
        gSc.stage,
        gSc.present[0] ? 1u : 0u, gSc.devId[0], gSc.reg04[0], gSc.reg07[0], gSc.reg2b[0],
        gSc.present[1] ? 1u : 0u, gSc.devId[1], gSc.reg04[1], gSc.reg07[1], gSc.reg2b[1],
        gSc.pdqcCalls, gSc.i2cFail);
    IOLockUnlock(gSc.lock);
    return n > 0 && static_cast<size_t>(n) < room ? static_cast<unsigned>(n) : 0;
}
