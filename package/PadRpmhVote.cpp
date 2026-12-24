// SPDX-License-Identifier: BSD-2-Clause-Patent
// Coordinated APSS RSC DRV2 (TCS 2) RPMh vote aggregator for OPD2404 / SM8650.
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/libkern.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

#include "PadPlatformLock.h"
#include "PadRpmhVote.h"
#include "QcomRpmh.h"

namespace {

constexpr uint64_t kCmdDbPhys  = 0x81c60000ull;
constexpr size_t   kCmdDbBytes = 0x20000u;
constexpr uint64_t kRscPhys    = 0x17a20000ull;
constexpr size_t   kRscBytes   = 0x10000u;
constexpr uint32_t kRscTcsOff  = 0xd00u;
constexpr unsigned kOwnedTcs   = 2u;
constexpr unsigned kMaxTracked = 16u;

struct TrackedRes {
    uint32_t addr;
    uint8_t slave;
    uint32_t votes[OPD2404_RPMH_CLIENT_COUNT];
    uint32_t active; // bitmask of clients that have written this entry
    uint32_t lastAgg;
};

IOSimpleLock *gTableLock = nullptr;
TrackedRes gTracked[kMaxTracked]{};
unsigned gTrackedCount = 0;

IOLock *gDbLock = nullptr;
uint8_t *gCmdDbCopy = nullptr;
IOMemoryMap *gRscMap = nullptr;
volatile uint32_t *gRscVa = nullptr;
uint32_t gSendStats[3] = {}; // ok, fail, busy

static inline uint32_t rd32(volatile uint32_t *base, uint32_t off) { return base[off / 4u]; }
static inline void wr32(volatile uint32_t *base, uint32_t off, uint32_t v) { base[off / 4u] = v; }
static inline uint16_t le16(const uint8_t *p) { return uint16_t(p[0] | (uint16_t(p[1]) << 8)); }
static inline uint32_t le32(const uint8_t *p) { return uint32_t(le16(p)) | (uint32_t(le16(p + 2)) << 16); }

static void ensureLocks() {
    if (!__atomic_load_n(&gTableLock, __ATOMIC_ACQUIRE)) {
        IOSimpleLock *l = IOSimpleLockAlloc();
        IOSimpleLock *empty = nullptr;
        if (l && !__atomic_compare_exchange_n(&gTableLock, &empty, l, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED))
            IOSimpleLockFree(l);
    }
    if (!__atomic_load_n(&gDbLock, __ATOMIC_ACQUIRE)) {
        IOLock *l = IOLockAlloc();
        IOLock *empty = nullptr;
        if (l && !__atomic_compare_exchange_n(&gDbLock, &empty, l, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED))
            IOLockFree(l);
    }
}

static bool ensureCmdDb() {
    if (__atomic_load_n(&gCmdDbCopy, __ATOMIC_ACQUIRE)) return true;
    ensureLocks();
    if (!gDbLock) return false;
    IOLockLock(gDbLock);
    if (!gCmdDbCopy) {
        auto *desc = IOMemoryDescriptor::withPhysicalAddress(
            kCmdDbPhys, kCmdDbBytes,
            static_cast<IODirection>(IOOptionBits(kIODirectionInOut) | IOOptionBits(kIOMemoryMapperNone)));
        IOMemoryMap *map = desc ? desc->createMappingInTask(kernel_task, 0, kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        if (desc) desc->release();
        uint8_t *copy = map ? static_cast<uint8_t *>(IOMallocData(kCmdDbBytes)) : nullptr;
        if (map && copy) {
            auto *src = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
            auto *dst = reinterpret_cast<uint32_t *>(copy);
            for (size_t i = 0; i < kCmdDbBytes / 4u; ++i) dst[i] = src[i];
            if (le32(copy + 4u) == QCOM_CMD_DB_MAGIC) {
                __atomic_store_n(&gCmdDbCopy, copy, __ATOMIC_RELEASE);
                copy = nullptr;
            }
        }
        if (copy) IOFreeData(copy, kCmdDbBytes);
        if (map) map->release();
    }
    const bool ok = gCmdDbCopy != nullptr;
    IOLockUnlock(gDbLock);
    return ok;
}

static volatile uint32_t *ensureRsc() {
    volatile uint32_t *va = __atomic_load_n(&gRscVa, __ATOMIC_ACQUIRE);
    if (va) return va;
    ensureLocks();
    if (!gDbLock) return nullptr;
    IOLockLock(gDbLock);
    if (!gRscVa) {
        auto *desc = IOMemoryDescriptor::withPhysicalAddress(
            kRscPhys, kRscBytes,
            static_cast<IODirection>(IOOptionBits(kIODirectionInOut) | IOOptionBits(kIOMemoryMapperNone)));
        gRscMap = desc ? desc->createMappingInTask(kernel_task, 0, kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        if (desc) desc->release();
        if (gRscMap) {
            auto *p = reinterpret_cast<volatile uint32_t *>(gRscMap->getVirtualAddress());
            if (rd32(p, 0u) == 0x30200u)
                __atomic_store_n(&gRscVa, p, __ATOMIC_RELEASE);
        }
    }
    va = gRscVa;
    IOLockUnlock(gDbLock);
    return va;
}

static uint32_t mergeBcmLocked(const TrackedRes &r, uint32_t commitBit) {
    uint32_t sumX = 0, maxY = 0;
    bool anyValid = false;
    for (unsigned c = 0; c < OPD2404_RPMH_CLIENT_COUNT; ++c) {
        if (!(r.active & (1u << c))) continue;
        const uint32_t w = r.votes[c];
        if (!(w & (1u << 29))) continue;
        anyValid = true;
        const uint32_t x = w & 0x3fffu;
        // ACV (0x50068) encodes a bitmask (e.g. bit 2) rather than additive bandwidth.
        sumX = (r.addr == 0x50068u) ? (sumX | x) : (sumX + x);
        const uint32_t y = (w >> 14) & 0x3fffu;
        if (y > maxY) maxY = y;
    }
    if (!anyValid) return commitBit;
    if (sumX > 0x3fffu) sumX = 0x3fffu;
    if (maxY > 0x3fffu) maxY = 0x3fffu;
    return commitBit | (1u << 29) | (maxY << 14) | sumX;
}

static uint32_t mergeArcLocked(const TrackedRes &r) {
    uint32_t best = 0;
    for (unsigned c = 0; c < OPD2404_RPMH_CLIENT_COUNT; ++c) {
        if ((r.active & (1u << c)) && r.votes[c] > best) best = r.votes[c];
    }
    return best;
}

} // namespace

extern "C" uint32_t opd2404_rpmh_merge_write(unsigned client, uint32_t addr, uint32_t rawWord) {
    if (client >= OPD2404_RPMH_CLIENT_COUNT || !addr) return rawWord;
    const uint8_t slave = static_cast<uint8_t>((addr >> 16) & 7u);
    if (slave != 3u && slave != 5u) return rawWord;
    // Skip ARC timer (.tmr) addresses (bit 2 set, e.g. 0x30084).
    if (slave == 3u && (addr & 0x4u)) return rawWord;
    ensureLocks();
    if (!gTableLock) return rawWord;
    const IOInterruptState st = IOSimpleLockLockDisableInterrupt(gTableLock);
    TrackedRes *slot = nullptr;
    for (unsigned i = 0; i < gTrackedCount; ++i) {
        if (gTracked[i].addr == addr) { slot = &gTracked[i]; break; }
    }
    if (!slot && gTrackedCount < kMaxTracked) {
        slot = &gTracked[gTrackedCount++];
        slot->addr = addr;
        slot->slave = slave;
    }
    uint32_t out = rawWord;
    if (slot) {
        slot->votes[client] = rawWord;
        slot->active |= (1u << client);
        out = (slave == 3u) ? mergeArcLocked(*slot)
                            : mergeBcmLocked(*slot, rawWord & (1u << 30));
        slot->lastAgg = out;
    }
    IOSimpleLockUnlockEnableInterrupt(gTableLock, st);
    return out;
}

extern "C" bool opd2404_rpmh_lookup(const char *name, Opd2404RpmhInfo *out) {
    if (!name || !out || !ensureCmdDb()) return false;
    bzero(out, sizeof(*out));
    const uint8_t *db = __atomic_load_n(&gCmdDbCopy, __ATOMIC_ACQUIRE);
    char id[8] = {};
    for (unsigned i = 0; i < 8u && name[i]; ++i) id[i] = name[i];
    for (unsigned s = 0; s < 8u; ++s) {
        const uint8_t *sl = db + 8u + 16u * s;
        const uint16_t sid = le16(sl);
        if (!sid) break;
        const size_t heads = 144u + le16(sl + 2u);
        const size_t data = 144u + le16(sl + 4u);
        const size_t count = le16(sl + 6u);
        if (heads + count * 24u > kCmdDbBytes) return false;
        for (size_t e = 0; e < count; ++e) {
            const uint8_t *en = db + heads + 24u * e;
            if (memcmp(en, id, 8u) != 0) continue;
            const uint32_t addr = le32(en + 16u);
            const size_t auxLen = le16(en + 20u);
            const size_t auxAt = data + le16(en + 22u);
            if (!addr || auxAt + auxLen > kCmdDbBytes) return false;
            out->address = addr;
            if (sid == 5u && auxLen == 8u) {
                out->unit = le32(db + auxAt);
                out->width = le16(db + auxAt + 4u);
                out->vcd = db[auxAt + 6u];
            } else if (sid == 3u) {
                for (size_t l = 0; l + 1u < auxLen && out->level_count < 16u; l += 2u) {
                    const uint16_t lv = le16(db + auxAt + l);
                    if (out->level_count && !lv) break;
                    out->levels[out->level_count++] = lv;
                }
            }
            return true;
        }
    }
    return false;
}

extern "C" uint32_t opd2404_rpmh_arc_index(const Opd2404RpmhInfo *info, uint32_t level) {
    if (!info || !info->level_count || !level) return 0u;
    for (unsigned i = 0; i < info->level_count; ++i) {
        if (info->levels[i] >= level) return i;
    }
    return info->level_count - 1u;
}

extern "C" uint32_t opd2404_rpmh_encode_bcm(const Opd2404RpmhInfo *info, uint64_t abKbps,
                                            uint64_t ibKbps, uint32_t busWidth, bool commit) {
    uint32_t word = commit ? (1u << 30) : 0u;
    if (!info || !info->unit || !info->width || !busWidth || (!abKbps && !ibKbps)) return word;
    auto toVote = [&](uint64_t kbps) -> uint32_t {
        if (!kbps) return 0u;
        const uint64_t bps = (kbps * 1000ull * info->width + busWidth - 1u) / busWidth;
        const uint64_t v = (bps + info->unit - 1u) / info->unit;
        if (v > 0x3fffull) return 0x3fffu;
        return v ? static_cast<uint32_t>(v) : 1u;
    };
    const uint32_t x = toVote(abKbps);
    const uint32_t y = toVote(ibKbps);
    return word | (1u << 29) | (y << 14) | x;
}

extern "C" bool opd2404_rpmh_send(unsigned client, const uint32_t *addrs, const uint32_t *vals,
                                  unsigned count) {
    if (!addrs || !vals || !count || count > 4u) return false;
    volatile uint32_t *rsc = ensureRsc();
    if (!rsc) { __atomic_fetch_add(&gSendStats[1], 1u, __ATOMIC_RELAXED); return false; }

    const QcomRscLayout layout = qcom_rsc_layout(rd32(rsc, 0u));
    const uint32_t bit = 1u << kOwnedTcs;
    const uint32_t own = kRscTcsOff + kOwnedTcs * layout.tcs_stride;

    PadPlatformGuard guard(PadPlatformResource::Rpmh);
    if (!guard) { __atomic_fetch_add(&gSendStats[1], 1u, __ATOMIC_RELAXED); return false; }

    uint32_t merged[4] = {};
    for (unsigned i = 0; i < count; ++i)
        merged[i] = opd2404_rpmh_merge_write(client, addrs[i], vals[i]);

    const uint32_t irqEn = rd32(rsc, kRscTcsOff);
    if (irqEn == UINT32_MAX) {
        __atomic_fetch_add(&gSendStats[2], 1u, __ATOMIC_RELAXED);
        return false;
    }
    bool tcsReady = false;
    for (unsigned w = 0; w < 500u; ++w) {
        const uint32_t st = rd32(rsc, own + layout.status);
        const uint32_t is = rd32(rsc, kRscTcsOff + layout.irq_status);
        if (st == 1u) {
            if (is & bit) {
                QcomRpmhWrite clrOps[16];
                const unsigned cn = qcom_rpmh_finish(&layout, kOwnedTcs, clrOps, 16u);
                for (unsigned ci = 0; ci < cn; ++ci) wr32(rsc, kRscTcsOff + clrOps[ci].offset, clrOps[ci].value);
                wr32(rsc, own + layout.wait_for_cmpl, 0u);
                __asm__ volatile("dsb sy" ::: "memory");
            }
            if (!(rd32(rsc, kRscTcsOff + layout.irq_status) & bit)) {
                tcsReady = true;
                break;
            }
        }
        IODelay(10);
    }
    if (!tcsReady) {
        __atomic_fetch_add(&gSendStats[2], 1u, __ATOMIC_RELAXED);
        return false;
    }

    QcomRpmhWrite ops[32];
    unsigned n = qcom_rpmh_active_request(&layout, kOwnedTcs, addrs, merged, count, ops, 32u);
    if (!n) { __atomic_fetch_add(&gSendStats[1], 1u, __ATOMIC_RELAXED); return false; }

    wr32(rsc, kRscTcsOff, irqEn | bit);
    for (unsigned i = 0; i < n; ++i) wr32(rsc, kRscTcsOff + ops[i].offset, ops[i].value);
    __asm__ volatile("dsb sy" ::: "memory");
    bool done = false;
    for (unsigned i = 0; i < 3000u; ++i) {
        if ((rd32(rsc, kRscTcsOff + layout.irq_status) & bit) &&
            rd32(rsc, own + layout.status) == 1u) {
            done = true;
            break;
        }
        IODelay(10);
    }
    wr32(rsc, own + layout.control, 1u << 16);
    n = qcom_rpmh_finish(&layout, kOwnedTcs, ops, 32u);
    for (unsigned i = 0; i < n; ++i) wr32(rsc, kRscTcsOff + ops[i].offset, ops[i].value);
    wr32(rsc, own + layout.wait_for_cmpl, 0u);
    wr32(rsc, kRscTcsOff, (rd32(rsc, kRscTcsOff) & ~bit) | (irqEn & bit));
    __asm__ volatile("dsb sy" ::: "memory");

    __atomic_fetch_add(&gSendStats[done ? 0u : 1u], 1u, __ATOMIC_RELAXED);
    return done;
}

extern "C" void opd2404_rpmh_prepare_sleep_meta(void) {
    (void)ensureRsc();
    (void)ensureCmdDb();
}

static uint32_t gSleepCxAddr = 0;
static uint32_t gSleepCxWakeIdx = 0;
static uint32_t gSleepTcsProgrammed = 0;

extern "C" void opd2404_rpmh_prepare_sleep_cx(void) {
    (void)ensureRsc();
    Opd2404RpmhInfo cx{};
    if (opd2404_rpmh_lookup("cx.lvl", &cx) && cx.address) {
        gSleepCxAddr = cx.address;
        gSleepCxWakeIdx = opd2404_rpmh_arc_index(&cx, 256u);
    }
}

extern "C" int opd2404_rpmh_program_sleep_wake(bool enable) {
    // IRQ-safe programming of APSS RSC DRV2 SLEEP TCS (slot 3) and WAKE TCS (slot 5).
    // Stock SM8650 FDT qcom,tcs-config: active=0..2, sleep=3..4, wake=5..6, fastpath=7.
    volatile uint32_t *rsc = __atomic_load_n(&gRscVa, __ATOMIC_ACQUIRE);
    if (!rsc) return -1;
    const QcomRscLayout layout = qcom_rsc_layout(rd32(rsc, 0u));
    const uint32_t sleepBase = kRscTcsOff + 3u * layout.tcs_stride;
    const uint32_t wakeBase  = kRscTcsOff + 5u * layout.tcs_stride;

    // Always clear enable/control before reprogramming.
    wr32(rsc, sleepBase + layout.control, 0u);
    wr32(rsc, sleepBase + layout.cmd_enable, 0u);
    wr32(rsc, sleepBase + layout.wait_for_cmpl, 0u);
    wr32(rsc, wakeBase + layout.control, 0u);
    wr32(rsc, wakeBase + layout.cmd_enable, 0u);
    wr32(rsc, wakeBase + layout.wait_for_cmpl, 0u);
    __asm__ volatile("dsb sy" ::: "memory");

    if (!enable) {
        __atomic_store_n(&gSleepTcsProgrammed, 0u, __ATOMIC_RELEASE);
        return 0;
    }

    constexpr uint32_t kMsgWriteSleep = 8u | (1u << 16);            // fire-and-forget write
    constexpr uint32_t kMsgWriteWake  = 8u | (1u << 8) | (1u << 16); // response-required write

    uint32_t addrs[16] = {};
    uint32_t sleepVals[16] = {};
    uint32_t wakeVals[16] = {};
    unsigned count = 0;

    bool haveCx = false;
    const unsigned tracked = gTrackedCount < 15u ? gTrackedCount : 15u;
    for (unsigned i = 0; i < tracked; ++i) {
        const auto &r = gTracked[i];
        if (!r.addr) continue;
        if (r.addr == gSleepCxAddr) haveCx = true;
        addrs[count] = r.addr;
        sleepVals[count] = (r.slave == 3u) ? 0u : (1u << 30); // ARC=0 (off), BCM=0 bw + commit
        wakeVals[count] = r.lastAgg;
        ++count;
    }
    if (!haveCx && gSleepCxAddr && count < 16u) {
        addrs[count] = gSleepCxAddr;
        sleepVals[count] = 0u;
        wakeVals[count] = gSleepCxWakeIdx;
        ++count;
    }

    if (count == 0u) return 0;

    for (unsigned i = 0; i < count; ++i) {
        const uint32_t sc = sleepBase + i * layout.cmd_stride;
        wr32(rsc, sc + layout.cmd_msgid, kMsgWriteSleep);
        wr32(rsc, sc + layout.cmd_addr,  addrs[i]);
        wr32(rsc, sc + layout.cmd_data,  sleepVals[i]);

        const uint32_t wc = wakeBase + i * layout.cmd_stride;
        wr32(rsc, wc + layout.cmd_msgid, kMsgWriteWake);
        wr32(rsc, wc + layout.cmd_addr,  addrs[i]);
        wr32(rsc, wc + layout.cmd_data,  wakeVals[i]);
    }
    const uint32_t mask = (count >= 32u) ? 0xffffffffu : ((1u << count) - 1u);
    wr32(rsc, sleepBase + layout.wait_for_cmpl, 0u);
    wr32(rsc, sleepBase + layout.cmd_enable, mask);
    wr32(rsc, wakeBase + layout.wait_for_cmpl, mask);
    wr32(rsc, wakeBase + layout.cmd_enable, mask);
    __asm__ volatile("dsb sy" ::: "memory");

    __atomic_store_n(&gSleepTcsProgrammed, count, __ATOMIC_RELEASE);
    return static_cast<int>(count);
}

extern "C" unsigned opd2404_rpmh_report(char *buf, size_t size) {
    if (!buf || size < 32u) return 0u;
    size_t len = 0;
    auto app = [&](const char *fmt, ...) __attribute__((format(printf, 2, 3))) {
        if (len + 1u >= size) return;
        va_list ap;
        va_start(ap, fmt);
        int w = vsnprintf(buf + len, size - len, fmt, ap);
        va_end(ap);
        if (w > 0) len += (size_t(w) < size - len) ? size_t(w) : (size - len - 1u);
    };
    app("RPMH_VOTE: ok=%u fail=%u busy=%u tracked=%u",
        __atomic_load_n(&gSendStats[0], __ATOMIC_RELAXED),
        __atomic_load_n(&gSendStats[1], __ATOMIC_RELAXED),
        __atomic_load_n(&gSendStats[2], __ATOMIC_RELAXED),
        gTrackedCount);
    if (gTableLock) {
        TrackedRes snap[kMaxTracked];
        unsigned cnt = 0;
        const IOInterruptState st = IOSimpleLockLockDisableInterrupt(gTableLock);
        cnt = gTrackedCount;
        for (unsigned i = 0; i < cnt; ++i) snap[i] = gTracked[i];
        IOSimpleLockUnlockEnableInterrupt(gTableLock, st);
        for (unsigned i = 0; i < cnt; ++i) {
            const auto &r = snap[i];
            app(" [%#x=%#x:", r.addr, r.lastAgg);
            static const char kTag[4] = {'D', 'C', 'I', 'P'};
            for (unsigned c = 0; c < OPD2404_RPMH_CLIENT_COUNT; ++c) {
                if (r.active & (1u << c)) app("%c=%x,", kTag[c], r.votes[c]);
            }
            app("]");
        }
    }
    app("\n");
    return static_cast<unsigned>(len);
}
