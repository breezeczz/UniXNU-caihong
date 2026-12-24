// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal SM8650 (pineapple) REG_DMA v3 (0x30000) / LUTDMA command-list builder
// for DSPP0..3 IGC v4.0 (0x1260) and 3D Gamut v4.3 (0x1000).
// Matches sde_hw_reg_dma_v1.c (init_v3), sde_reg_dma.h, and
// sde_hw_reg_dma_v1_color_proc.c:4750-5105 verbatim.
#pragma once
#include <stdint.h>
#include <string.h>

namespace pad_dpu::lutdma {

constexpr uint64_t kPhys          = 0x0af80000ull;
constexpr size_t   kBytes         = 0x7000u;
constexpr uint32_t kSbBase        = 0x0800u; // Single-buffer DMA (IGC/Gamut)
constexpr uint32_t kOpModeOff     = 0x0004u;
// CTL_0 = 1 in sde_hw_mdss.h -> init_v3 sets queue1_off[CTL_0] = 0x1000 * 1 + 8.
constexpr uint32_t kCtl0Q1Cmd0    = 0x1008u;
constexpr uint32_t kCtl0Q1Cmd1    = 0x100cu;
constexpr uint32_t kCtl0IntrSt    = 0x1044u;
constexpr uint32_t kCtl0IntrClr   = 0x1048u;
constexpr uint32_t kCtl0Reset     = 0x1054u;
constexpr uint32_t kIntr4St       = 0x0170u;
constexpr uint32_t kIntr4Clr      = 0x01b0u;
constexpr uint32_t kDoneQ1Mask    = 1u << 4;
constexpr uint32_t kMdpClkCtrlOff = 0x12bcu; // MDP_TOP (0x1000) + 0x2bc
constexpr uint32_t kMdpClkCtrlBit = 1u << 20;

// Command opcodes (sde_hw_reg_dma_v1.c).
constexpr uint32_t kDecodeSelOp   = 0x18180114u;
constexpr uint32_t kSingleWriteOp = 1u << 28;
constexpr uint32_t kLutBusWriteOp = (1u << 30) | (1u << 29);
constexpr uint32_t kDsppAllMask   = (1u << 17) | (1u << 18) | (1u << 19) | (1u << 20);

// LUTBUS constants (sde_reg_dma.h).
constexpr uint32_t kBlockIgc      = 0u;
constexpr uint32_t kBlockGamut    = 1u;
constexpr uint32_t kTransIgc      = 3u; // 12 bytes per transfer
constexpr uint32_t kTransGamut    = 6u; // 24 bytes per transfer

// Layout inside a 64 KiB 256-byte-aligned SMMU buffer (slot 14).
constexpr size_t   kBufBytes      = 65536u;
constexpr size_t   kLastCmdOff    = 0xf000u;
constexpr unsigned kIgcEntries    = 257u;
constexpr unsigned kGamutTables   = 4u;
constexpr unsigned kGamutRows     = 1229u; // 17x17x17 split across 4 tables

inline void emitLastCmd(uint32_t *dst) {
    dst[0] = kDecodeSelOp;
    dst[1] = 0u;
}

// Build IGC v4.0 (0x1260) payload for DSPP0..3.
// If enable == false, emits disable write (0) to 0x1264.
// Otherwise packs 257 x (R,G,B) 12-bit entries shifted << 4, padded to 12B.
// Returns payload size in bytes (0 on error).
inline uint32_t buildIgc(uint8_t *buf, size_t cap, bool enable,
                         const uint16_t *r, const uint16_t *g, const uint16_t *b) {
    auto *w = reinterpret_cast<uint32_t *>(buf);
    if (!buf || cap < 2048u) return 0u;
    size_t n = 0u;
    w[n++] = kDecodeSelOp;
    w[n++] = kDsppAllMask;
    if (enable) {
        if (!r || !g || !b) return 0u;
        constexpr uint32_t rawBytes = kIgcEntries * 3u * 2u; // 1542
        constexpr uint32_t transBytes = kTransIgc * 4u;      // 12
        constexpr uint32_t padBytes = ((rawBytes + transBytes - 1u) / transBytes) * transBytes; // 1548
        constexpr uint32_t lutCount = padBytes / transBytes; // 129
        w[n++] = kLutBusWriteOp | kBlockIgc;
        w[n++] = (kTransIgc << 16) | lutCount;
        auto *u16 = reinterpret_cast<uint16_t *>(w + n);
        memset(u16, 0, padBytes);
        for (unsigned i = 0; i < kIgcEntries; ++i) {
            u16[i * 3u + 0u] = static_cast<uint16_t>((r[i] & 0xfffu) << 4);
            u16[i * 3u + 1u] = static_cast<uint16_t>((g[i] & 0xfffu) << 4);
            u16[i * 3u + 2u] = static_cast<uint16_t>((b[i] & 0xfffu) << 4);
        }
        n += padBytes / 4u;
        // 3 NOPs HW workaround (sde_hw_reg_dma_v1.c:393).
        w[n++] = 0u; w[n++] = 0u; w[n++] = 0u;
        w[n++] = kSingleWriteOp | (0x1260u + 0x4u);
        w[n++] = 1u << 8; // IGC_EN (bit 8)
    } else {
        w[n++] = kSingleWriteOp | (0x1260u + 0x4u);
        w[n++] = 0u;
    }
    return static_cast<uint32_t>(n * 4u);
}

// Build 3D Gamut v4.3 (0x1000) 17x17x17 payload for DSPP0..3.
// mode: 0 = disable, 1 = identity 17^3 LUT, 2 = warm 75%-c1 17^3 LUT (without GAMUT_MAP_EN).
// Verified against stock SM8650 libsdm-colormgr-algo.so ConvertGamutHelper +
// libsdmdal.so GetDrmGamut + sde_hw_reg_dma_v1_color_proc.c:5037:
//   idx = t + 4*j = a0 + 17*a1 + 289*a2, grid knots = min(c * 256, 4095),
//   col[t][j].c0 = out(a0), col[t][j].c2_c1 = (out(a1) << 16) | out(a2),
//   LUTBUS order = (c0, c2, c1) << 4.
// Returns payload size in bytes (0 on error).
inline uint32_t buildGamut(uint8_t *buf, size_t cap, uint32_t mode) {
    auto *w = reinterpret_cast<uint32_t *>(buf);
    if (!buf || cap < 32768u || mode > 2u) return 0u;
    size_t n = 0u;
    w[n++] = kDecodeSelOp;
    w[n++] = kDsppAllMask;
    if (mode != 0u) {
        constexpr uint32_t padBytes = kGamutTables * kGamutRows * 3u * 2u; // 29496
        constexpr uint32_t transBytes = kTransGamut * 4u;                  // 24
        constexpr uint32_t lutCount = padBytes / transBytes;               // 1229
        w[n++] = kLutBusWriteOp | kBlockGamut;
        w[n++] = (kTransGamut << 16) | lutCount;
        auto *u16 = reinterpret_cast<uint16_t *>(w + n);
        memset(u16, 0, padBytes);
        auto knot = [](unsigned c) -> uint16_t {
            return (c >= 16u) ? 4095u : static_cast<uint16_t>(c * 256u);
        };
        for (unsigned idx = 0; idx < 17u * 17u * 17u; ++idx) {
            const unsigned a0 = idx % 17u;
            const unsigned a1 = (idx / 17u) % 17u;
            const unsigned a2 = idx / (17u * 17u);
            const unsigned t = idx & 3u;
            const unsigned j = idx >> 2u;
            if (j >= kGamutRows) break;
            const uint16_t v0 = knot(a0);
            const uint16_t v1 = knot(a1);
            const uint16_t v2 = (mode == 2u) ? static_cast<uint16_t>((knot(a2) * 3u) / 4u) : knot(a2);
            const size_t base = (size_t(j) * kGamutTables + t) * 3u;
            u16[base + 0u] = static_cast<uint16_t>(v0 << 4);
            u16[base + 1u] = static_cast<uint16_t>(v1 << 4);
            u16[base + 2u] = static_cast<uint16_t>(v2 << 4);
        }
        n += padBytes / 4u;
        w[n++] = 0u; w[n++] = 0u; w[n++] = 0u;
        w[n++] = kSingleWriteOp | 0x1000u;
        w[n++] = 1u; // GAMUT_EN | mode17(0)<<2
    } else {
        w[n++] = kSingleWriteOp | 0x1000u;
        w[n++] = 0u;
    }
    return static_cast<uint32_t>(n * 4u);
}

inline uint32_t buildGamutIdentity(uint8_t *buf, size_t cap, bool enable) {
    return buildGamut(buf, cap, enable ? 1u : 0u);
}

// Build 3D Gamut v4.3 (0x1000) 17^3 payload from a factory RGB table indexed as
// rgbTable[r + 17*g + 289*b] = {R_out, G_out, B_out} (12-bit values).
// Maps into SM8650 DSPP hardware axes (a0=G, a1=R, a2=B) and LUTBUS order (c0=G, c2=R, c1=B).
inline uint32_t buildGamutTable(uint8_t *buf, size_t cap, const uint16_t (*rgbTable)[3]) {
    auto *w = reinterpret_cast<uint32_t *>(buf);
    if (!buf || cap < 32768u || !rgbTable) return 0u;
    size_t n = 0u;
    w[n++] = kDecodeSelOp;
    w[n++] = kDsppAllMask;
    constexpr uint32_t padBytes = kGamutTables * kGamutRows * 3u * 2u; // 29496
    constexpr uint32_t transBytes = kTransGamut * 4u;                  // 24
    constexpr uint32_t lutCount = padBytes / transBytes;               // 1229
    w[n++] = kLutBusWriteOp | kBlockGamut;
    w[n++] = (kTransGamut << 16) | lutCount;
    auto *u16 = reinterpret_cast<uint16_t *>(w + n);
    memset(u16, 0, padBytes);
    for (unsigned idx = 0; idx < 17u * 17u * 17u; ++idx) {
        const unsigned g = idx % 17u;
        const unsigned r = (idx / 17u) % 17u;
        const unsigned b = idx / (17u * 17u);
        const unsigned t = idx & 3u;
        const unsigned j = idx >> 2u;
        if (j >= kGamutRows) break;
        const uint16_t *src = rgbTable[r + 17u * g + 289u * b];
        const size_t base = (size_t(j) * kGamutTables + t) * 3u;
        u16[base + 0u] = static_cast<uint16_t>((src[1] & 0xfffu) << 4); // c0 = G
        u16[base + 1u] = static_cast<uint16_t>((src[0] & 0xfffu) << 4); // c2 = R
        u16[base + 2u] = static_cast<uint16_t>((src[2] & 0xfffu) << 4); // c1 = B
    }
    n += padBytes / 4u;
    w[n++] = 0u; w[n++] = 0u; w[n++] = 0u;
    w[n++] = kSingleWriteOp | 0x1000u;
    w[n++] = 1u; // GAMUT_EN | mode17(0)<<2
    return static_cast<uint32_t>(n * 4u);
}

inline uint32_t cmd1Word(uint32_t payloadBytes, bool lastCommand) {
    return (lastCommand ? (1u << 24) : 0u) | (1u << 22) | ((payloadBytes / 4u) & 0x3fffu);
}

} // namespace pad_dpu::lutdma
