// SPDX-License-Identifier: BSD-2-Clause-Patent
// Native IOSurface planes. 420v/x420 are video range, 420f/xf20 full.
// Reject tiled/private formats and unknown HDR transfer functions before
// WindowServer relinquishes the software composition route.
static bool padReadVideo(OSObject *surface, uint32_t format, const PadScanGeom &geom,
                         pad_dpu::Video &video) {
    if (native_legacy_surface_planes(surface) != 2u) return false;
    IOMemoryDescriptor *mem = native_legacy_surface_descriptor(surface);
    if (!mem || !mem->metaCast("IOMemoryDescriptor")) return false;
    const auto bytes = native_legacy_surface_allocation(surface);
    if (bytes > mem->getLength() || mem->getLength() > 64ull<<20) return false;
    pad_dpu::Plane planes[2]{};
    for (unsigned i=0; i<2; ++i) {
        planes[i] = {pad_surface_plane_offset(surface,i), native_legacy_surface_plane_stride(surface,i),
                     pad_surface_plane_width(surface,i), pad_surface_plane_height(surface,i),
                     pad_surface_plane_element(surface,i), pad_surface_plane_size(surface,i)};
    }
    unsigned matrix = planes[0].height <= 576 ? 601 : 709;
    uint32_t matrixSeed = 0, transferSeed = 0;
    OSObject *attr = pad_surface_copy_value(surface, "YCbCrMatrix", &matrixSeed);
    if (attr) {
        auto *s = OSDynamicCast(OSString, attr);
        if (s && s->isEqualTo("ITU_R_601_4")) matrix = 601;
        else if (s && s->isEqualTo("ITU_R_709_2")) matrix = 709;
        else if (s && s->isEqualTo("ITU_R_2020")) matrix = 2020;
        else matrix = 0;
        attr->release();
    }
    uint8_t transfer = static_cast<uint8_t>(pad_dpu::Transfer::Sdr);
    attr = pad_surface_copy_value(surface, "TransferFunction", &transferSeed);
    if (attr) {
        auto *s = OSDynamicCast(OSString, attr);
        bool known = false;
        if (s) {
            if (s->isEqualTo("ITU_R_709_2") || s->isEqualTo("sRGB") ||
                s->isEqualTo("ITU_R_2020") || s->isEqualTo("SMPTE_240M_1995")) {
                transfer = static_cast<uint8_t>(pad_dpu::Transfer::Sdr);
                known = true;
            } else if (s->isEqualTo("SMPTE_ST_2084_PQ")) {
                transfer = static_cast<uint8_t>(pad_dpu::Transfer::Pq);
                known = true;
            } else if (s->isEqualTo("ITU_R_2100_HLG")) {
                transfer = static_cast<uint8_t>(pad_dpu::Transfer::Hlg);
                known = true;
            } else if (s->isEqualTo("Linear")) {
                transfer = static_cast<uint8_t>(pad_dpu::Transfer::Linear);
                known = true;
            }
        }
        attr->release();
        if (!known) return false;
    }
    if (matrixSeed != transferSeed) return false;
    if (!pad_dpu::validateVideo(format, geom, planes, bytes, matrix, video)) return false;
    video.transfer = transfer;
    return true;
}

void padProgramVideo(unsigned i, uint32_t addr, const pad_dpu::Video &v) {
    const unsigned p = padPipe(i);
    if (padVigWasUbwc) padClearPipeErrors(p,true,i);
    // SDE linear pseudoplanar, H2V2, Y/CbCr, 2 components. In P010 the
    // most significant ten bits reside in each 16-bit sample.
    const uint32_t fmt = (3u<<23) | (2u<<19) | (1u<<15) | (1u<<12) | (1u<<9) | 0x3fu |
                         (v.ten ? (1u<<14)|(1u<<18) : 1u<<17);
    padWrite(p+0x14, addr + v.yBase);
    padWrite(p+0x18, addr + v.uvBase);
    padWrite(p+0x1c, 0);
    padWrite(p+0x20, 0);
    padWrite(p+0x24, v.yPitch | (v.uvPitch << 16));
    padWrite(p+0x28, 0);
    padWrite(p+0x30, fmt);
    padWrite(p+0x34, 0x201u);
    padWrite(p+0x38, (padOpModeSaved[i] & ~1u) | (1u<<31));
    padWrite(p+0x44, 0);
    padWrite(p+0x48, padFetchCfgSaved[i]);
    const unsigned csc = p+0x1a04;
    const int16_t *c = pad_dpu::csc(v);
    for (unsigned j=0; j<9; j+=2) {
        uint32_t w = unsigned(c[j]) & 0x1fffu;
        if (j+1<9) w |= (unsigned(c[j+1]) & 0x1fffu) << 16;
        padWrite(csc + j*2, w);
    }
    for (unsigned j=0; j<3; ++j) {
        padWrite(csc+0x14+4*j, v.full ? 1023u : (64u<<16) | (j ? 960u : 940u));
        padWrite(csc+0x20+4*j, 1023u);
        padWrite(csc+0x2c+4*j, j ? 0xfe00u : v.full ? 0 : 0xffc0u);
        padWrite(csc+0x38+4*j, 0);
    }
    padWrite(p+0x1a00, 3u);
    const auto tr = static_cast<pad_dpu::Transfer>(v.transfer);
    const uint32_t ucsc = pad_dpu::ucscOpMode(tr, padDstTransfer());
    padWrite(p+0x700u, ucsc);
    padWrite(p+0x200u, 0u);
    opd2404_dpu_setup_pipe_qos(i, false, true, true, true);
}
