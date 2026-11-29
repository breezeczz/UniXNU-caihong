// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2404 / SM8650 read-only TSENS v2 thermal sensor driver (tsens0..tsens2 TM blocks).
// Starts asynchronously on a kernel worker thread so it never blocks display/Wi-Fi bring-up,
// and reads only the TM status registers (matching PadA750Dcvs.inc, never touching SROT).
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <libkern/c++/OSSharedPtr.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "PadThermal.h"

extern "C" {
volatile uint32_t opd2404_thermal_stage = 0;
volatile uint32_t opd2404_thermal_samples = 0;
volatile int32_t opd2404_thermal_now[PAD_THERMAL_GROUPS];
volatile int32_t opd2404_thermal_peak[PAD_THERMAL_GROUPS];
}

namespace {
struct Window {
    OSSharedPtr<IOMemoryMap> map;
    volatile uint32_t *va = nullptr;
};

Window gTm[PAD_THERMAL_CONTROLLERS];
volatile uint32_t gValidMask[PAD_THERMAL_CONTROLLERS];
volatile uint32_t gOver[PAD_THERMAL_CONTROLLERS];
volatile uint32_t gStarted = 0;
volatile uint8_t gBusy = 0;

bool mapReadOnly(Window &w, uint64_t pa)
{
    IODeviceMemory *mem = IODeviceMemory::withRange(pa, PAD_THERMAL_WINDOW);
    if (!mem) return false;
    w.map = OSSharedPtr<IOMemoryMap>(mem->map(kIOMapAnywhere | kIOMapInhibitCache | kIOMapReadOnly), OSNoRetain);
    mem->release();
    w.va = w.map ? reinterpret_cast<volatile uint32_t *>(w.map->getVirtualAddress()) : nullptr;
    return w.va != nullptr;
}

inline uint32_t rd(const Window &w, uint32_t offset)
{
    return w.va[offset / 4u];
}

void formatTemp(char *out, size_t room, size_t &used, int32_t mc)
{
    if (used + 1 >= room) return;
    int n = 0;
    if (mc == PAD_THERMAL_NONE) {
        n = snprintf(out + used, room - used, "-");
    } else {
        const int32_t tenths = mc / 100;
        const int32_t mag = tenths < 0 ? -tenths : tenths;
        n = snprintf(out + used, room - used, "%s%d.%d", tenths < 0 ? "-" : "", mag / 10, mag % 10);
    }
    if (n > 0) {
        used += (static_cast<size_t>(n) < room - used) ? static_cast<size_t>(n) : (room - used - 1);
    }
}

void thermalWorker(void *, wait_result_t)
{
    thread_set_thread_name(current_thread(), "opd2404-thermal");
    IOSleep(1500);

    for (unsigned g = 0; g < PAD_THERMAL_GROUPS; ++g) {
        opd2404_thermal_now[g] = PAD_THERMAL_NONE;
        opd2404_thermal_peak[g] = PAD_THERMAL_NONE;
    }

    for (unsigned c = 0; c < PAD_THERMAL_CONTROLLERS; ++c) {
        if (!mapReadOnly(gTm[c], pad_thermal_tm_base[c])) {
            __atomic_store_n(&opd2404_thermal_stage, 0x10u + c, __ATOMIC_RELEASE);
            thread_terminate(current_thread());
            return;
        }
    }

    __atomic_store_n(&opd2404_thermal_stage, 1u, __ATOMIC_RELEASE);
    opd2404_thermal_sample();
    opd2404_thermal_level_start();
    thread_terminate(current_thread());
}
} // namespace

extern "C" void opd2404_thermal_sample(void)
{
    if (__atomic_load_n(&opd2404_thermal_stage, __ATOMIC_ACQUIRE) < 1u) return;
    if (__atomic_exchange_n(&gBusy, 1u, __ATOMIC_ACQUIRE)) return;

    int32_t groupMax[PAD_THERMAL_GROUPS];
    for (unsigned g = 0; g < PAD_THERMAL_GROUPS; ++g) groupMax[g] = PAD_THERMAL_NONE;

    for (unsigned c = 0; c < PAD_THERMAL_CONTROLLERS; ++c) {
        uint32_t validBits = 0, upper = 0, critical = 0;
        const unsigned count = pad_thermal_sensor_count[c];
        for (unsigned s = 0; s < count; ++s) {
            uint32_t status[PAD_THERMAL_READ_TRIES];
            unsigned reads = 0;
            do {
                status[reads] = rd(gTm[c], PAD_THERMAL_TM_STATUS + 4u * s);
            } while (!(status[reads++] & PAD_THERMAL_STATUS_VALID) && reads < PAD_THERMAL_READ_TRIES);

            const uint32_t last = status[reads - 1];
            if (last == UINT32_MAX) continue;
            int32_t mc = PAD_THERMAL_NONE;
            if (pad_thermal_pick(status, reads, &mc) && mc >= -40000 && mc <= 150000) {
                validBits |= 1u << s;
                const unsigned g = pad_thermal_group_of[c][s];
                if (groupMax[g] == PAD_THERMAL_NONE || mc > groupMax[g]) groupMax[g] = mc;
                const uint32_t flags = (last >> PAD_THERMAL_STATUS_FLAGS_SHIFT) & PAD_THERMAL_STATUS_FLAGS_MASK;
                if (flags & 4u) upper |= 1u << s;
                if (flags & 0x18u) critical |= 1u << s;
            }
        }
        __atomic_store_n(&gValidMask[c], validBits, __ATOMIC_RELEASE);
        __atomic_store_n(&gOver[c], upper | (critical << 16), __ATOMIC_RELEASE);
    }

    for (unsigned g = 0; g < PAD_THERMAL_GROUPS; ++g) {
        __atomic_store_n(&opd2404_thermal_now[g], groupMax[g], __ATOMIC_RELEASE);
        const int32_t prev = __atomic_load_n(&opd2404_thermal_peak[g], __ATOMIC_RELAXED);
        if (groupMax[g] != PAD_THERMAL_NONE && (prev == PAD_THERMAL_NONE || groupMax[g] > prev)) {
            __atomic_store_n(&opd2404_thermal_peak[g], groupMax[g], __ATOMIC_RELEASE);
        }
    }
    __atomic_add_fetch(&opd2404_thermal_samples, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&opd2404_thermal_stage, 2u, __ATOMIC_RELEASE);
    __atomic_store_n(&gBusy, 0u, __ATOMIC_RELEASE);
}

extern "C" void opd2404_thermal_start(void)
{
    unsigned expected = 0;
    if (!__atomic_compare_exchange_n(&gStarted, &expected, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return;

    unsigned disabled = 0;
    if (PE_parse_boot_argn("opd2404-thermal-off", &disabled, sizeof(disabled)) && disabled == 1u)
        return;

    thread_t thread = THREAD_NULL;
    if (kernel_thread_start(thermalWorker, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
}

extern "C" unsigned opd2404_thermal_report(char *out, size_t room)
{
    if (!out || room < 2) return 0;
    const uint32_t stage = __atomic_load_n(&opd2404_thermal_stage, __ATOMIC_ACQUIRE);
    if (!stage) return 0;
    if (stage == 1u || stage == 2u) opd2404_thermal_sample();

    size_t used = 0;
    int n = snprintf(out, room, "OPD2404 thermal: stage=%u n=%u",
                     __atomic_load_n(&opd2404_thermal_stage, __ATOMIC_ACQUIRE),
                     __atomic_load_n(&opd2404_thermal_samples, __ATOMIC_ACQUIRE));
    if (n > 0) used = (static_cast<size_t>(n) < room) ? static_cast<size_t>(n) : (room - 1);

    for (unsigned g = 0; g < PAD_THERMAL_GROUPS && used + 2 < room; ++g) {
        n = snprintf(out + used, room - used, " %s=", pad_thermal_group_name[g]);
        if (n > 0) used += (static_cast<size_t>(n) < room - used) ? static_cast<size_t>(n) : (room - used - 1);
        formatTemp(out, room, used, __atomic_load_n(&opd2404_thermal_now[g], __ATOMIC_ACQUIRE));
        if (used + 2 < room) out[used++] = '/';
        formatTemp(out, room, used, __atomic_load_n(&opd2404_thermal_peak[g], __ATOMIC_ACQUIRE));
    }
    if (used + 2 < room) {
        n = snprintf(out + used, room - used, " valid=%x,%x,%x over=%x,%x,%x\n",
                     __atomic_load_n(&gValidMask[0], __ATOMIC_RELAXED),
                     __atomic_load_n(&gValidMask[1], __ATOMIC_RELAXED),
                     __atomic_load_n(&gValidMask[2], __ATOMIC_RELAXED),
                     __atomic_load_n(&gOver[0], __ATOMIC_RELAXED),
                     __atomic_load_n(&gOver[1], __ATOMIC_RELAXED),
                     __atomic_load_n(&gOver[2], __ATOMIC_RELAXED));
        if (n > 0) used += (static_cast<size_t>(n) < room - used) ? static_cast<size_t>(n) : (room - used - 1);
    }
    if (used + 2 < room) {
        used += opd2404_thermal_level_report(out + used, room - used);
    }
    return static_cast<unsigned>(used);
}
