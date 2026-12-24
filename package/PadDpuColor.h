// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace pad_dpu {
// IOMFBGammaTable has one extra endpoint. The 26C5035r control methods
// transfer all three arrays together, in R, G, B order.
struct Gamma {
    uint32_t rgb[3][257];
};
static_assert(sizeof(Gamma) == 0xc0c);
struct Matrix {
    int64_t q[9];
};
static_assert(sizeof(Matrix) == 72);
struct SwapMatrix {
    int64_t pre[3];
    Matrix transform;
    int64_t post[3];
};
static_assert(sizeof(SwapMatrix) == 120);
// Full affine transform y = m * x + offset (Q32.32 normalized [0, 1]).
struct AffineMatrix {
    Matrix m;
    int64_t offset[3];
};
constexpr int64_t one = 1LL << 32;
constexpr Matrix unity = {{one,0,0,0,one,0,0,0,one}};
constexpr AffineMatrix unityAffine = {unity, {0,0,0}};
constexpr unsigned gammaOne = 65536;

// Standard 4x4 Bayer ordered dithering matrix (16 x 4-bit entries).
constexpr uint8_t kBayer4x4[16] = {
    0,  8,  2, 10,
    12, 4, 14,  6,
    3, 11,  1,  9,
    15, 7, 13,  5,
};

enum class Transfer : uint8_t {
    Sdr     = 0, // sRGB / Rec.709 / Rec.2020 SDR
    Linear  = 1, // Linear light (e.g. RGhA FP16)
    Pq      = 2, // SMPTE ST 2084 (HDR10)
    Hlg     = 3, // ITU-R BT.2100 HLG
    Gamma22 = 4, // Pure 2.2 power curve
};

struct PixelFormat {
    uint32_t srcFormat;
    uint32_t unpackPattern;
    uint8_t bpp;
    bool is10Bit;
    bool isFp16;
    bool defaultLinear;
};

// Decode interleaved RGB/10-bit/FP16 IOSurface FourCC to SM8650 SSPP register words.
// Matches sde_formats.c + sde_hw_sspp.c:409-456 (unpack_tight=1, unpack_align_msb=0).
inline bool decodePixelFormat(uint32_t fourcc, uint32_t planes,
                              uint32_t defaultFmt, uint32_t defaultPat,
                              PixelFormat &out) {
    const uint32_t bgraFmt = defaultFmt ? defaultFmt : 0x237ffu;
    const uint32_t bgraPat = (3u << 24) | ((defaultPat ? defaultPat : 0x03020001u) & 0xffffffu);
    if ((fourcc == 0x42475241u && planes == 0u) || (fourcc == 0x26424741u && planes <= 1u)) {
        out = {bgraFmt, bgraPat, 4u, false, false, false};
        return true;
    }
    if (fourcc == 0x6c313072u && planes == 0u) {
        // 'l10r': kCVPixelFormatType_ARGB2101010LEPacked (B10G10R10A2 = DRM ARGB2101010).
        // SDE_FORMAT_FLAG_DX = BIT(14).
        out = {0x237ffu | (1u << 14), 0x03020001u, 4u, true, false, false};
        return true;
    }
    if (fourcc == 0x52476841u && planes == 0u) {
        // 'RGhA': kCVPixelFormatType_64RGBAHalf (R16G16B16A16F = DRM ABGR16161616F).
        // SDE_FORMAT_FLAG_FP16: COLOR_16BIT(3)x4 | ALPHA | unpack=3 | tight | BIT(16)|BIT(10)|BIT(9).
        out = {0x237ffu | (1u << 16), 0x03010002u, 8u, false, true, true};
        return true;
    }
    return false;
}

// Compute SM8650 SSPP_UCSC control register word (+0x700 REC0 / +0x1700 REC1).
// Matches sde_hw_color_proc_v4.c:1061-1236 verbatim.
inline uint32_t ucscOpMode(Transfer src, Transfer dst, bool unmult = false, bool alphaDither = false) {
    uint32_t v = 0u;
    if (src != dst) {
        if (src != Transfer::Linear) {
            v |= (1u << 1); // UCSC_IGC_EN
            if (src == Transfer::Gamma22) v |= (1u << 9);
            else if (src == Transfer::Hlg) v |= (1u << 8) | (1u << 9);
            else if (src == Transfer::Pq) v |= (1u << 10);
            // Sdr -> sRGB (bits 10:8 = 0)
        }
        if (dst != Transfer::Linear) {
            v |= (1u << 4); // UCSC_GC_EN
            if (dst == Transfer::Pq) v |= (1u << 5);
            else if (dst == Transfer::Gamma22) v |= (1u << 6);
            else if (dst == Transfer::Hlg) v |= (1u << 5) | (1u << 6);
            // Sdr -> sRGB (bits 6:5 = 0)
        }
    }
    if (unmult) v |= (1u << 0) | (1u << 18);
    if (alphaDither) v |= (1u << 17);
    return v;
}

// Compute SM8650 SSPP_FP16 control register word (+0x200 REC0 / +0x280 REC1).
// Matches sde_hw_color_proc_v4.c:646-730 verbatim.
inline uint32_t fp16OpMode(Transfer src, Transfer dst) {
    uint32_t v = 0u;
    if (src == Transfer::Linear && dst != Transfer::Linear) {
        v |= (1u << 4); // FP16_GC_EN
        if (dst == Transfer::Pq) v |= (1u << 5);
    } else if (src == Transfer::Sdr && dst == Transfer::Linear) {
        v |= (1u << 1); // FP16_IGC_EN
    }
    return v;
}

struct Hsic {
    uint32_t flags; // BIT0=hue, BIT1=sat, BIT2=val, BIT3=cont
    int32_t hue;    // 12-bit signed/masked
    int32_t sat;    // 16-bit signed/masked
    int32_t val;    // 8-bit signed/masked
    int32_t cont;   // 8-bit signed/masked
};

inline void linearGamma(Gamma &g) {
    for (auto &color : g.rgb)
        for (unsigned i=0; i<=256; ++i) color[i] = i * (gammaOne / 256);
}
inline bool validGamma(const Gamma &g, bool &linear) {
    linear = true;
    for (const auto &color : g.rgb) {
        for (unsigned i=0; i<=256; ++i) {
            if (color[i] > gammaOne) return false;
            unsigned nominal = i * (gammaOne / 256);
            if (color[i] != nominal && color[i] + 1u != nominal) linear = false;
        }
    }
    return true;
}
inline uint32_t sample(const uint32_t *src, unsigned i) {
    const unsigned n = i * 256, j = n / 1023, f = n % 1023;
    uint32_t value = src[j] * (1023-f);
    if (f) value += src[j+1] * f;
    return (value + gammaOne/2) / gammaOne;
}
inline uint32_t gcPair(const Gamma &g, unsigned channel, unsigned pair) {
    // Qualcomm GC stores channels G, B, R, two samples per FIFO word.
    const uint32_t *src = g.rgb[(channel+1)%3];
    return sample(src,pair*2) | (sample(src,pair*2+1)<<16);
}
inline bool validCoeff(int64_t x) {
    // Signed S3.15 values in PCC v4.0. Reject coefficients that would wrap.
    return x >= -4*one && x <= 4*one - (1<<17);
}
inline bool validMatrix(const Matrix &m) {
    for (int64_t x : m.q) if (!validCoeff(x)) return false;
    return true;
}
inline bool validAffine(const AffineMatrix &a) {
    if (!validMatrix(a.m)) return false;
    for (int64_t c : a.offset) if (!validCoeff(c)) return false;
    return true;
}
inline bool isUnityAffine(const AffineMatrix &a) {
    for (unsigned i = 0; i < 9u; ++i) if (a.m.q[i] != unity.q[i]) return false;
    for (unsigned i = 0; i < 3u; ++i) if (a.offset[i] != 0) return false;
    return true;
}
inline uint32_t pccCoeff(int64_t x) {
    return uint32_t((x + (1<<16) - (x<0)) >> 17) & 0x3ffffu;
}
inline bool combine(const Matrix &a, const Matrix &b, Matrix &out) {
    // Stay within signed 64 bit during the 3 terms of each dot product.
    // Inputs have at most two integer magnitude bits. Q27 multiplies
    // preserve 12 more fractional bits than the final PCC conversion.
    if (!validMatrix(a) || !validMatrix(b)) return false;
    for (unsigned i=0; i<3; ++i) for (unsigned j=0; j<3; ++j) {
        int64_t acc=0;
        for (unsigned k=0; k<3; ++k)
            acc += ((a.q[3*i+k]+16)>>5) * ((b.q[3*k+j]+16)>>5);
        out.q[3*i+j] = (acc + (1<<21)) >> 22;
    }
    return validMatrix(out);
}
// Convert Apple SwapMatrix y = M * (x + pre) + post into y = M * x + (M*pre + post).
inline bool swapToAffine(const SwapMatrix &s, AffineMatrix &out) {
    if (!validMatrix(s.transform)) return false;
    for (unsigned i = 0; i < 3u; ++i)
        if (!validCoeff(s.pre[i]) || !validCoeff(s.post[i])) return false;
    out.m = s.transform;
    for (unsigned i = 0; i < 3u; ++i) {
        int64_t acc = 0;
        for (unsigned k = 0; k < 3u; ++k)
            acc += ((s.transform.q[3*i+k] + 16) >> 5) * ((s.pre[k] + 16) >> 5);
        out.offset[i] = ((acc + (1 << 21)) >> 22) + s.post[i];
    }
    return validAffine(out);
}
// Compose two affine transforms: out(x) = a(b(x)) = a.m * (b.m * x + b.offset) + a.offset.
inline bool combineAffine(const AffineMatrix &a, const AffineMatrix &b, AffineMatrix &out) {
    if (!combine(a.m, b.m, out.m)) return false;
    for (unsigned i = 0; i < 3u; ++i) {
        if (!validCoeff(a.offset[i]) || !validCoeff(b.offset[i])) return false;
        int64_t acc = 0;
        for (unsigned k = 0; k < 3u; ++k)
            acc += ((a.m.q[3*i+k] + 16) >> 5) * ((b.offset[k] + 16) >> 5);
        out.offset[i] = ((acc + (1 << 21)) >> 22) + a.offset[i];
    }
    return validAffine(out);
}
// Decode Apple 26C62 IOMobileFramebufferLegacy layer transform (request + 0x268 + l*4)
// into SM8650 SSPP flip bits (bit 0 = FLIP_LR, bit 1 = FLIP_UD).
// Empirically verified via live WindowServer CATransform3D on OPD2404:
//   0 = identity, 5 = H-flip scale(-1,1), 4 = V-flip scale(1,-1), 2 = 180 deg scale(-1,-1).
//   1/3/6/7 (90/270 deg rotations / transposes) and unknown flags are rejected.
inline bool decodeIomfbTransform(uint32_t raw, uint8_t &outFlip) {
    switch (raw) {
    case 0u: outFlip = 0u; return true;
    case 5u: outFlip = 1u; return true; // FLIP_LR
    case 4u: outFlip = 2u; return true; // FLIP_UD
    case 2u: outFlip = 3u; return true; // FLIP_LR | FLIP_UD (180 deg)
    default: outFlip = 0u; return false;
    }
}
} // namespace pad_dpu
