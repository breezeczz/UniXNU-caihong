// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

class IOMemoryDescriptor;
namespace pad_dpu {
struct UbwcEntry {
    uint64_t physical;
    IOMemoryDescriptor *compDesc;
    uint32_t totalBytes, pixelOffset, pixelPitch, flagPitch, users;
};

// One flag byte per 16x4 BGRA block. Both pitches are programmed in
// 16-bit fields. Do bounds checks on the far edge of the actual crop.
inline bool ubwcCovers(uint32_t bytes, uint32_t offset, uint32_t pitch, uint32_t flags,
                      uint64_t right, uint64_t bottom) {
    return bytes<=(64u<<20) && offset>=4096 && offset<bytes && !(offset&4095u) &&
           pitch && pitch<=0xffff && !(pitch&255u) && flags && flags<=0xffff && !(flags&63u) &&
           right && bottom && right<=pitch/4 && bottom<=(bytes-offset)/pitch &&
           (right+15)/16<=flags && (bottom+3)/4<=offset/flags;
}

enum class Registration { Rejected, Added, Shared };
// The owner keeps a layout alive until BO_FREE. Dropping the least
// recently registered entry would silently reinterpret compressed data
// as linear on its next flip. A full table refuses the new association.
template<unsigned N>
Registration registerUbwc(UbwcEntry (&entries)[N], const UbwcEntry &incoming) {
    if (!incoming.physical || (incoming.physical&4095u) ||
        !ubwcCovers(incoming.totalBytes,incoming.pixelOffset,incoming.pixelPitch,incoming.flagPitch,
                   incoming.pixelPitch/4,1)) return Registration::Rejected;
    UbwcEntry *empty=nullptr;
    for (auto &entry:entries) {
        if (!entry.physical) {
            if (!empty) empty=&entry;
            continue;
        }
        if (entry.physical!=incoming.physical) {
            if (incoming.compDesc && entry.compDesc==incoming.compDesc) return Registration::Rejected;
            continue;
        }
        if (entry.compDesc!=incoming.compDesc || entry.totalBytes!=incoming.totalBytes ||
            entry.pixelOffset!=incoming.pixelOffset || entry.pixelPitch!=incoming.pixelPitch ||
            entry.flagPitch!=incoming.flagPitch || entry.users==UINT32_MAX) return Registration::Rejected;
        // A companion is released by its own unique descriptor. Direct
        // registrations are released independently by each importing BO.
        if (!entry.compDesc) ++entry.users;
        return Registration::Shared;
    }
    if (!empty) return Registration::Rejected;
    *empty=incoming;
    empty->users=1;
    return Registration::Added;
}

template<unsigned N>
bool releaseDirect(UbwcEntry (&entries)[N], uint64_t physical) {
    for (auto &entry:entries) {
        if (entry.physical!=physical || entry.compDesc || !entry.users) continue;
        if (!--entry.users) {
            entry={};
            return true;
        }
        return false;
    }
    return false;
}
} // namespace pad_dpu
