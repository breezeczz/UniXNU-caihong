// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>
#include "PadDpuColor.h"
#include "PadDpuLutDma.h"

int main() {
    using namespace pad_dpu;
    // 1. Pixel format decoding (BGRA, &BGA, l10r, RGhA).
    PixelFormat pf{};
    assert(decodePixelFormat(0x42475241u, 0, 0x237ffu, 0x03020001u, pf));
    assert(pf.srcFormat == 0x237ffu && pf.unpackPattern == 0x03020001u && pf.bpp == 4u && !pf.is10Bit && !pf.isFp16);
    assert(decodePixelFormat(0x6c313072u, 0, 0x237ffu, 0x03020001u, pf));
    assert(pf.srcFormat == 0x277ffu && pf.unpackPattern == 0x03020001u && pf.bpp == 4u && pf.is10Bit);
    assert(decodePixelFormat(0x52476841u, 0, 0x237ffu, 0x03020001u, pf));
    assert(pf.srcFormat == 0x337ffu && pf.unpackPattern == 0x03010002u && pf.bpp == 8u && pf.isFp16 && pf.defaultLinear);
    assert(!decodePixelFormat(0x77333072u, 0, 0x237ffu, 0x03020001u, pf)); // wide-range w30r not decoded as plain 10b

    // 2. UCSC & FP16 transfer bits.
    assert(ucscOpMode(Transfer::Sdr, Transfer::Sdr) == 0u);
    assert(ucscOpMode(Transfer::Pq, Transfer::Sdr) == ((1u << 1) | (1u << 10) | (1u << 4)));
    assert(ucscOpMode(Transfer::Hlg, Transfer::Sdr) == ((1u << 1) | (1u << 8) | (1u << 9) | (1u << 4)));
    assert(fp16OpMode(Transfer::Linear, Transfer::Sdr) == (1u << 4));
    assert(fp16OpMode(Transfer::Linear, Transfer::Pq) == ((1u << 4) | (1u << 5)));
    assert(fp16OpMode(Transfer::Sdr, Transfer::Sdr) == 0u);

    // 3. Affine PCC pre/post offset composition.
    SwapMatrix sm{};
    sm.transform = unity;
    sm.pre[0] = one / 4;   // +0.25
    sm.post[0] = one / 8;  // +0.125 -> total +0.375
    sm.post[1] = -one / 2; // -0.5
    AffineMatrix am{};
    assert(swapToAffine(sm, am));
    assert(!isUnityAffine(am));
    assert(pccCoeff(am.offset[0]) == ((3u * 32768u) / 8u));
    assert(pccCoeff(am.offset[1]) == (uint32_t(-16384) & 0x3ffffu));
    AffineMatrix base = unityAffine;
    base.m.q[0] = 2 * one; // scale R by 2
    AffineMatrix comp{};
    assert(combineAffine(am, base, comp));
    assert(comp.m.q[0] == 2 * one && comp.offset[0] == (3 * one) / 8);

    // 4. LUTDMA v3 IGC & Gamut command-list builders.
    std::vector<uint8_t> buf(lutdma::kBufBytes, 0);
    uint16_t lut[257]{};
    for (unsigned i = 0; i < 257; ++i) lut[i] = static_cast<uint16_t>((i * 4095u) / 256u);
    const uint32_t igcBytes = lutdma::buildIgc(buf.data(), lutdma::kLastCmdOff, true, lut, lut, lut);
    assert(igcBytes == (2u + 2u + 387u + 3u + 2u) * 4u);
    const auto *w = reinterpret_cast<const uint32_t *>(buf.data());
    assert(w[0] == 0x18180114u && w[1] == 0x001e0000u);
    assert(w[2] == ((1u << 30) | (1u << 29) | 0u) && w[3] == ((3u << 16) | 129u));
    assert(w[igcBytes / 4u - 2u] == ((1u << 28) | 0x1264u) && w[igcBytes / 4u - 1u] == (1u << 8));

    const uint32_t gmtBytes = lutdma::buildGamutIdentity(buf.data(), lutdma::kLastCmdOff, true);
    assert(gmtBytes == (2u + 2u + 7374u + 3u + 2u) * 4u);
    assert(gmtBytes < lutdma::kLastCmdOff);
    assert(w[2] == ((1u << 30) | (1u << 29) | 1u) && w[3] == ((6u << 16) | 1229u));
    assert(w[gmtBytes / 4u - 2u] == ((1u << 28) | 0x1000u) && w[gmtBytes / 4u - 1u] == 1u);
    const auto *gu = reinterpret_cast<const uint16_t *>(w + 4);
    // idx=1 -> (a0=1,a1=0,a2=0), t=1, j=0; idx=17 -> (0,1,0), t=1, j=4; idx=289 -> (0,0,1), t=1, j=72.
    assert(gu[3] == (256u << 4) && gu[4] == 0u && gu[5] == 0u);
    assert(gu[(4u * 4u + 1u) * 3u + 1u] == (256u << 4) && gu[(4u * 4u + 1u) * 3u + 2u] == 0u);
    assert(gu[(72u * 4u + 1u) * 3u + 2u] == (256u << 4) && gu[(72u * 4u + 1u) * 3u + 1u] == 0u);
    // idx=16 -> (16,0,0), t=0, j=4 -> clamped to 4095.
    assert(gu[(4u * 4u + 0u) * 3u + 0u] == (4095u << 4));
    // mode=2 warm 75% on a2 (c1).
    assert(lutdma::buildGamut(buf.data(), lutdma::kLastCmdOff, 2u) == gmtBytes);
    assert(gu[(72u * 4u + 1u) * 3u + 2u] == (192u << 4));
    assert(lutdma::buildGamut(buf.data(), lutdma::kLastCmdOff, 3u) == 0u);

    // 5. buildGamutTable (QDCM 17^3 [r + 17*g + 289*b] -> DSPP axes a0=G,a1=R,a2=B, LUTBUS c0=G,c2=R,c1=B).
    static uint16_t qdcmTbl[4913][3]{};
    for (unsigned b = 0; b < 17u; ++b)
        for (unsigned g = 0; g < 17u; ++g)
            for (unsigned r = 0; r < 17u; ++r) {
                const unsigned q = r + 17u * g + 289u * b;
                qdcmTbl[q][0] = static_cast<uint16_t>((r == 16u) ? 4095u : r * 256u); // R
                qdcmTbl[q][1] = static_cast<uint16_t>((g == 16u) ? 4095u : g * 256u); // G
                qdcmTbl[q][2] = static_cast<uint16_t>((b == 16u) ? 3072u : b * 192u); // B * 0.75
            }
    assert(lutdma::buildGamutTable(buf.data(), lutdma::kLastCmdOff, qdcmTbl) == gmtBytes);
    assert(gu[3] == (256u << 4) && gu[4] == 0u && gu[5] == 0u);                         // (G=1,R=0,B=0) -> c0=G
    assert(gu[(4u * 4u + 1u) * 3u + 1u] == (256u << 4));                                 // (G=0,R=1,B=0) -> c2=R
    assert(gu[(72u * 4u + 1u) * 3u + 2u] == (192u << 4));                                // (G=0,R=0,B=1) -> c1=B
    assert(gu[(4u * 4u + 0u) * 3u + 0u] == (4095u << 4));                                // (G=16,R=0,B=0) -> 4095

    // 6. Apple 26C62 IOMFB 0x268 transform decoding.
    uint8_t fl = 99u;
    assert(decodeIomfbTransform(0u, fl) && fl == 0u);
    assert(decodeIomfbTransform(5u, fl) && fl == 1u); // H-flip -> FLIP_LR
    assert(decodeIomfbTransform(4u, fl) && fl == 2u); // V-flip -> FLIP_UD
    assert(decodeIomfbTransform(2u, fl) && fl == 3u); // 180 deg -> FLIP_LR|FLIP_UD
    assert(!decodeIomfbTransform(1u, fl));            // 90 deg rejected
    assert(!decodeIomfbTransform(3u, fl));            // 270 deg rejected
    assert(!decodeIomfbTransform(6u, fl));            // transpose rejected
    assert(!decodeIomfbTransform(7u, fl));            // anti-transpose rejected
    assert(!decodeIomfbTransform(8u, fl));            // unknown bit rejected

    std::puts("pad_dpu_lutdma: OK");
    return 0;
}
